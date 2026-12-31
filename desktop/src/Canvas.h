// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Project.h"
#include <QLineF>
#include <QPolygonF>
#include <QTimer>
#include <QWidget>

class QPushButton;
class QFutureWatcherBase;

namespace moon {
class Scene;
struct Label;

// Install once on QApplication to cover dialogs and controls created later.
void protectSettingsFromWheel();

class Canvas final : public QWidget {
    Q_OBJECT
public:
    enum class Tool { Pan, Paint, Erase, Polygon, Pick, Repick, Region, Info };

    explicit Canvas(QWidget *parent = nullptr);
    ~Canvas() override;
    void setDocument(const Project *project, Scene *scene);
    void refresh(bool sceneChanged = true);
    // The same layout can retain its displayed text and pending refinement.
    void refreshLayers() { toolBackground={}; refresh(false); }
    void setAdjustingLayers(bool value);
    void fit();
    void actualSize();
    void zoomBy(double factor);
    void centerOn(QPointF pixel);
    QRectF visiblePhotoRect() const;
    double scale() const { return zoom; }
    struct View {
        bool fitting, labels, mask;
        double zoom;
        QPointF centre;
    };
    View view() const;
    void restoreView(const View &state);
    QPointF photoPoint(QPointF view) const { return (view - origin) / zoom; }
    QPointF viewPoint(QPointF pixel) const { return origin + pixel * zoom; }

    Tool tool() const { return mode; }
    void setNavigationOnly(bool value);
    bool navigationOnly() const { return navigating; }
    bool maskTool() const { return brush() || mode == Tool::Polygon; }
    void setTool(Tool value);
    void setBrushDiameter(double pixels);
    void setShowLabels(bool value);
    void setShowMask(bool value);
    void setShowAnchors(bool value);
    void setSuspectAnchor(int index);
    void setAnchorOffsets(const QList<QLineF> &lines);
    void setShowCandidates(bool value);
    void setCandidateOutlines(bool value);
    void setCandidateNumbers(bool value);
    void setCandidates(const QList<MNCandidate> &values);
    void selectCandidate(int index);

signals:
    void labelMoved(QString id, QPointF position);
    void decorationMoved(QString key, QPointF position);
    void renameRequested(QString id);
    void detailsRequested(QString id);
    void hideRequested(QString id);
    void picked(QPointF pixel);
    void candidateSelected(int index);
    void candidateRepicked(int index, QPointF pixel);
    void regionPicked(QRectF pixels);
    void toolChanged();
    void maskAdded(QJsonObject operation);
    void cancelled();
    void zoomChanged(double factor);
    void message(QString text);
    void fileDropped(QString path);
    void openRequested();
    void demoRequested();

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void keyReleaseEvent(QKeyEvent *) override;
    void focusOutEvent(QFocusEvent *) override;
    void leaveEvent(QEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;
    bool event(QEvent *) override;

private:
    enum class Gesture { Idle, Panning, Menu, Label, Decoration, Brush, Region };
    const Project *project = nullptr;
    Scene *scene = nullptr;
    Tool mode = Tool::Pan;
    Gesture gesture = Gesture::Idle;
    Qt::MouseButton pressButton = Qt::NoButton;
    QPointF origin, pressView, initialPosition, hoverView;
    double zoom = 1, brushRadius = 40;
    bool fitting = true, space = false, hovering = false, click = false, navigating = false;
    bool showLabels = true, showMask = true, showAnchors = true;
    bool showCandidates = true, candidateOutlines = false, candidateNumbers = false;

    std::optional<quint64> scrollTime;
    std::optional<double> scrollPixels;
    QTimer settle;
    QFutureWatcherBase *sharpening = nullptr;
    QList<std::shared_ptr<const QPixmap>> visibleText;
    bool prepareNextFrame = false, adjustingLayers = false;
    QString dragKey, selectedLabel;
    std::unique_ptr<Label> beforeDrag;
    QPolygonF stroke;
    struct MaskStroke {
        QPolygonF path;
        QRectF bounds;
        double radius;
        bool erase;
    };
    QJsonArray maskOperations;
    QList<MaskStroke> masks;
    qsizetype paintedMasks = 0;
    QImage maskOverlay, toolBackground;
    QList<MNCandidate> candidates;
    QList<QLineF> anchorOffsets;
    int selected = -1, suspect = -1;
    QPushButton *open, *demo;

    bool ready() const { return project && scene && !project->image.isNull(); }
    bool brush() const { return mode == Tool::Paint || mode == Tool::Erase; }
    bool reviewing() const { return showCandidates && (mode == Tool::Pan || mode == Tool::Repick); }
    bool moving() const { return gesture == Gesture::Label || gesture == Gesture::Decoration; }
    bool interactiveLabels() const;
    const Label *selection() const;
    bool onOverview(QPointF pixel) const;
    QRectF photoRect() const;
    bool inside(QPointF pixel) const;
    QPointF bounded(QPointF view) const;
    void updatePointer();
    void layoutWelcome();
    void paintWelcome(QPainter &painter) const;
    enum class Navigation { Initial, Single, Continuous };
    void fitToWindow(Navigation);
    void zoomAt(QPointF view, double target, Navigation);
    void viewChanged(Navigation);
    double trackpadSteps(QWheelEvent *event);
    bool panByKey(int key);
    void syncMasks(const QJsonArray &operations);
    void renderMask(qreal ratio);
    void cancelSharpening();
    void paintBackground(QPainter &painter);
    void paintGuides(QPainter &painter) const;
    void paintTool(QPainter &painter, QRectF dirty) const;
    void updateBrush(QPointF previousHover);
    void appendPoint(QPointF view, bool final = false);
    void commitStroke();
    bool beginMove(QPointF pixel);
    void dragTo(QPointF view);
    void finishMove(bool commit);
    QString labelAt(QPointF view) const;
    void labelMenu(QString id, QPoint global);
    int candidateAt(QPointF view) const;
};
} // namespace moon
