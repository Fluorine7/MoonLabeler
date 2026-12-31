// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Canvas.h"
#include "References.h"
#include "Scene.h"
#include <QMainWindow>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QPointer>
#include <functional>

class QAction;
class QComboBox;
class QCloseEvent;
class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QPushButton;
class QTabWidget;
class QToolButton;
class QVBoxLayout;

namespace moon {
inline constexpr auto desktopVersion = MOONLABELER_DESKTOP_VERSION;
class CaptureTime;
class Window final : public QMainWindow {
public:
    explicit Window(QWidget *parent = nullptr);
    ~Window() override;
    bool open(const QString &path);
    void openInteractive(const QString &path);
    void exportTo(const QString &path, bool svg);
    const Project &document() const { return project; }
    const Scene &view() const { return scene; }
protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *object, QEvent *event) override;
private:
    struct Calibration;
    Calibration *calibration = nullptr;
    enum class Update { Values, Light, Moved, Layout, Prepared };
    enum class MaskStep { None, Edit, Undo, Redo };
    struct MaskSource {
        QJsonValue mask, report;
        void remember(const Project &p);
    };
    struct State {
        QJsonObject json;
        std::optional<Camera> camera;
        std::shared_ptr<const Elevation> importedDem;
        QString importedDemPath;
        MaskSource maskSource;
        MaskStep maskStep = MaskStep::None;
        Update mode;
        explicit State(const Window &window, Update update = Update::Layout);
        void apply(Project &p) const;
    };
    struct Document {
        Project project;
        Scene scene;
        QDateTime filenameTime;
        bool relocated = false;
    };
    struct Result {
        std::shared_ptr<Document> prepared;
        bool committed = false;
        std::optional<Solution> solution;
        std::optional<Reference> reference;
        std::optional<QList<MNCandidate>> craters;
        QString error;
        bool match = false;
        std::function<void()> accept;
    };
    Catalog catalog;
    Project project;
    Scene scene;
    QString language, pickedId;
    QList<State> past, future;
    QList<QJsonValue> maskPast, maskFuture;
    MaskSource maskSource;
    QJsonObject saved, pendingStyle;
    QElapsedTimer coalesce;
    QString recentKey;
    bool syncing = false, committingEditor = false, closing = false;
    int selectedCandidate = -1;
    QList<MNCandidate> candidates;
    std::optional<Reference> reference;
    QJsonObject referenceInputs;
    QPointer<QDialog> featureDialog;
    std::optional<bool> recognitionGuided;
    Task task;
    QFutureWatcher<Result> watcher;

    Canvas *canvas = nullptr;
    QTabWidget *tabs = nullptr;
    CaptureTime *photoTime = nullptr, *simulationTime = nullptr;
    QLabel *zoom = nullptr, *summary = nullptr, *feedback = nullptr;
    QProgressBar *activity = nullptr;
    QPushButton *stop = nullptr;
    QWidget *topBar = nullptr, *fileTools = nullptr, *viewTools = nullptr, *settingsTools = nullptr;
    QAction *showToolbar = nullptr, *undo = nullptr, *redo = nullptr;
    QAction *exportPngAction = nullptr, *exportSvgAction = nullptr;
    QList<QAction *> documentActions;
    QList<std::function<void()>> readers;
    QListWidget *labels = nullptr, *anchors = nullptr, *detections = nullptr;
    QPushButton *nameEditor = nullptr, *nameDetails = nullptr;
    QPushButton *undoMask = nullptr, *redoMask = nullptr;
    QLineEdit *filter = nullptr;
    QLineEdit *search = nullptr;
    QComboBox *region = nullptr;
    QPushButton *pick = nullptr, *identify = nullptr;
    QLabel *preview = nullptr, *referenceStatus = nullptr;

    void setup();
    QWidget *toolbar(bool labelsVisible, bool maskVisible);
    void connections();
    QWidget *calibrationPanel();
    QWidget *annotationPanel();
    QWidget *referencePanel();
    void commitEditor();
    bool commitCaptureTime();
    void sync(bool labelsChanged = true);
    void actions();
    void updateDocumentUi();
    void inform(const QString &text);
    void showError(const QString &text);
    void guard(std::function<void()> action);
    bool confirmClose();
    void choose(bool projectsOnly = false);
    void loadInteractive(const QString &path, const QString &replacement = {});
    Document prepareDocument(const QString &path, const QString &replacement, const Project &current) const;
    void acceptDocument(Document &&document);
    void acceptPrepared(Document &&document, bool resetPending = true);
    void updateCatalog(const QString &localFile = {});
    bool save(bool as = false);
    void exportFile(bool svg);
    void switchLanguage(const QString &code);
    void updateScene(Update mode);
    void change(std::function<void()> edit, Update mode = Update::Values, const QString &key = {},
                MaskStep maskStep = MaskStep::None);
    void restore(bool forward);
    void refreshLabels(bool visibilityOnly = false);
    void refreshAnchors();
    void refreshReference();
    void resetCatalogSearch();
    QString editableName(const Feature &feature) const;
    void rename(const QString &id);
    void details(const QString &id);
    void addPoint(const QString &id, QPointF p);
    void editMask(const QJsonObject &op);
    void writeMask(const QJsonValue &mask);
    void recordMask(const QJsonValue &before, const QJsonValue &after, MaskStep step);
    void restoreMask(bool forward);
    void setCandidates(const QList<MNCandidate> &values, int index = 0);
    void showCandidates();
    void exportCandidates();
    void recognizePhoto();
    void recognitionFailed(bool guided, const QString &error);
    void resetCalibrationPanel();
    QJsonObject annotationStyle() const;
    void stageStyle(const QJsonObject &updates);
    void applyStyle();
    void run(const QString &description, std::function<Result(const Project &,MNTask *)> operation,
             bool allowNavigation=true);
    void finished();
    void saveReferenceFiles();
    void previewReference();
    void importElevation(const QString &path);
    void setTerrain(const QString &field, QJsonValue value);
    QComboBox *finder();
    QString selectedName(QComboBox *box) const;

    // Controls bind their read side once. Reloads and Undo run them with edits disabled.
    void onSync(std::function<void()> reader);
    QPushButton *button(const QString &text, std::function<void()> action, const QString &name = {});
    QCheckBox *toggle(const QString &text, std::function<bool()> read, std::function<void(bool)> write);
    QComboBox *selector(const QList<QPair<QString, QVariant>> &options,
                        std::function<QVariant()> read, std::function<void(QVariant)> write);
};

bool confirmReplace(QWidget *owner,const QString &title,const QString &question,const QString &files);

// Shared panel layout. Controls are owned by the containing widget.
QCheckBox *panelCheckBox(const QString &text);
QWidget *row(std::initializer_list<QWidget *> items);
QString featureTypeLabel(const QString &kind);
QLabel *note(const QString &text);
void field(QVBoxLayout *layout,const QString &caption,QWidget *widget);
QVBoxLayout *section(QVBoxLayout *layout,const QString &title,bool expanded = false, QToolButton **toggle = nullptr);
QWidget *page(QVBoxLayout *&content, QWidget *header = nullptr);
} // namespace moon
