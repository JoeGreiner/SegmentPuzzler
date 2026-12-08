#ifndef SEGMENTCOUPLER_MAINWINDOW_H
#define SEGMENTCOUPLER_MAINWINDOW_H


#include <QMainWindow>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <memory>

#include "src/controllers/SignalControl.h"
#include "src/viewers/OrthoViewer.h"
#include "src/notes/NoteStore.h"

class TaskRunner;
class SegmentTableDialog;
class SelectedSegmentationAutosave;
class QCloseEvent;
class AboutDialog;
class CitationDialog;
namespace segment_puzzler::notes {
class NoteListDialog;
}

class MainWindow : public QMainWindow {
Q_OBJECT


public:
    MainWindow();
    ~MainWindow() override;
    SignalControl* mySignalControl;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

public slots:
    void loadSegmentationSample();
    void receiveStatusMessage(const QString& string, int timeoutMs = 0);

private slots:
    void showHotkeys();
    void showCitation();
    void showSegmentTable();
    void showNotesDialog();
    void showLayerRenderOrder();
    void arm3DSegmentSplit();
    void exportDebugInformation();
    void showLoggingSettings();
    void showRecoverySettings();
    void showVoxelSpacingSettings();

private:
    enum class PendingQuit {
        None,
        WindowClose,
        ApplicationQuit
    };

    OrthoViewer *myOrthowindow;
    QMenu *dataMenu;
    QMenu *segmentationMenu;
    QMenu *viewMenu;
    QMenu *settingsMenu;
    QMenu *helpMenu;

    QAction *openHotkeysAction;
    QAction *loadSampleSegmentationAction;
    QAction *showSegmentTableAction = nullptr;
    QAction *toggleShowNotePinsAction = nullptr;
    QAction *splitSegment3DAction = nullptr;
    QAction *voxelSpacingAction = nullptr;
    QAction *recoverySettingsAction = nullptr;
    std::shared_ptr<Graph> graph;
    std::shared_ptr<GraphBase> graphBase;
    std::unique_ptr<TaskRunner> taskRunner;
    std::unique_ptr<SelectedSegmentationAutosave> selectedSegmentationAutosave;
    segment_puzzler::notes::NoteStore *noteStore = nullptr;
    QPointer<SegmentTableDialog> segmentTableDialog;
    QPointer<segment_puzzler::notes::NoteListDialog> noteListDialog;
    QPointer<AboutDialog> aboutDialog;
    QPointer<CitationDialog> citationDialog;
    QString selectedNoteId;
    PendingQuit pendingQuit = PendingQuit::None;
    bool discardQuitConfirmed = false;
    bool discardNotesQuitConfirmed = false;
    bool quitApproved = false;

    void installInitialFileDropHandling();
    void registerDropTarget(QWidget *widget);
    bool confirmOrDeferQuit(PendingQuit requestedQuit);
    void continuePendingQuit();
    void update3DSegmentSplitActionState();
    void exportViewSeries(AnnotationSliceViewer *viewer);
    void handleNotePlacementRequested(int localX, int localY, int localZ);
    void jumpToNote(const QString &noteId, bool restoreLayers);
    void syncNotePinsToViewer();
    segment_puzzler::notes::VoxelCoord currentLocalVolumeDims() const;
    segment_puzzler::notes::NoteMarkdownHeader buildNoteMarkdownHeader() const;
    bool saveNotes();
    bool loadNotes();
    bool confirmDiscardUnsavedNotes(const QString &actionDescription);
};

#endif //SEGMENTCOUPLER_MAINWINDOW_H
