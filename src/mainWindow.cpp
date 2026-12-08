#include "mainWindow.h"
#include "src/qtUtils/AboutDialog.h"
#include "src/qtUtils/CitationDialog.h"
#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDialog>
#include <QStatusBar>
#include <QScreen>
#include <QSpinBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDropEvent>
#include <QFileDialog>
#include <QFont>
#include <QHeaderView>
#include <QMimeData>
#include <QLineEdit>
#include <QLabel>
#include <QInputDialog>
#include <QListWidget>
#include <QPointer>
#include <QSettings>
#include <QStyle>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QFormLayout>
#include <QWindow>
#include <algorithm>
#include <initializer_list>
#include <optional>
#include <utility>
#include "src/utils/utils.h"
#include "src/utils/ExportPathUtils.h"
#include "src/utils/systemStats.h"
#include "src/qtUtils/WindowStats.h"
#include "src/controllers/SignalControl.h"
#include "src/viewers/OrthoViewer.h"
#include "src/qtUtils/TaskRunner.h"
#include "src/qtUtils/ApplicationQuitEventFilter.h"
#include "src/qtUtils/SelectedSegmentationAutosave.h"
#include "src/qtUtils/SegmentTableDialog.h"
#include "src/qtUtils/LoggingSettingsDialog.h"
#include "src/qtUtils/ImageNormalizationSettingsDialog.h"
#include "src/qtUtils/GraphicsSettings.h"
#include "src/qtUtils/VoxelSpacingDialog.h"
#include "src/notes/NoteListDialog.h"
#include "src/utils/AppLogger.h"

MainWindow::~MainWindow() = default;

namespace {

bool debugLayerLayoutEnabled() {
    static const bool enabled = !qgetenv("SEGMENTPUZZLER_DEBUG_LAYER_LAYOUT").isEmpty();
    return enabled;
}

QStringList localFilesFromMimeData(const QMimeData *mimeData) {
    QStringList localFiles;
    if (mimeData == nullptr || !mimeData->hasUrls()) {
        return localFiles;
    }

    for (const QUrl &url : mimeData->urls()) {
        const QString fileName = url.toLocalFile();
        if (!fileName.isEmpty()) {
            localFiles.push_back(fileName);
        }
    }

    return localFiles;
}

std::optional<std::vector<itkSignalBase *>> requestLayerRenderOrder(
    QWidget *parent,
    const std::vector<itkSignalBase *> &currentOrder) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Layer Render Order"));
    dialog.resize(420, 360);

    auto *layout = new QVBoxLayout(&dialog);
    auto *instructions = new QLabel(
        QObject::tr(
            "Layers are drawn from top to bottom. The first item is at the bottom of the "
            "composite; the last item is on top. Drag items to change the order."),
        &dialog);
    instructions->setWordWrap(true);
    layout->addWidget(instructions);

    auto *layerList = new QListWidget(&dialog);
    layerList->setDragDropMode(QAbstractItemView::InternalMove);
    layerList->setDefaultDropAction(Qt::MoveAction);
    for (std::size_t index = 0; index < currentOrder.size(); ++index) {
        itkSignalBase *signal = currentOrder[index];
        QString displayName = signal != nullptr ? signal->name : QObject::tr("<missing layer>");
        if (signal != nullptr && !signal->getIsActive()) {
            displayName += QObject::tr(" (hidden)");
        }

        auto *item = new QListWidgetItem(displayName, layerList);
        item->setData(Qt::UserRole, QVariant::fromValue(static_cast<qulonglong>(index)));
    }
    if (layerList->count() > 0) {
        layerList->setCurrentRow(0);
    }
    layout->addWidget(layerList, 1);

    auto *buttonBox =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttonBox, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttonBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttonBox);

    if (dialog.exec() != QDialog::Accepted) {
        return std::nullopt;
    }

    std::vector<itkSignalBase *> reorderedSignals;
    reorderedSignals.reserve(currentOrder.size());
    for (int row = 0; row < layerList->count(); ++row) {
        bool validIndex = false;
        const qulonglong index =
            layerList->item(row)->data(Qt::UserRole).toULongLong(&validIndex);
        if (!validIndex || index >= currentOrder.size()) {
            return std::nullopt;
        }
        reorderedSignals.push_back(currentOrder[static_cast<std::size_t>(index)]);
    }
    return reorderedSignals;
}

void showWindowWithinAvailableScreen(QMainWindow *window) {
    if (window == nullptr) {
        return;
    }

    window->show();
    QTimer::singleShot(0, window, [window]() {
        QScreen *screen = nullptr;
        if (window->windowHandle() != nullptr) {
            screen = window->windowHandle()->screen();
        }
        if (screen == nullptr) {
            screen = QGuiApplication::primaryScreen();
        }

        if (screen == nullptr) {
            return;
        }

        const QRect availableGeometry = screen->availableGeometry();
        const QRect frameGeometry = window->frameGeometry();
        const QRect contentGeometry = window->geometry();

        const int leftFrameMargin = contentGeometry.left() - frameGeometry.left();
        const int topFrameMargin = contentGeometry.top() - frameGeometry.top();
        const int rightFrameMargin = frameGeometry.right() - contentGeometry.right();
        const int bottomFrameMargin = frameGeometry.bottom() - contentGeometry.bottom();

        QRect targetGeometry = availableGeometry.adjusted(leftFrameMargin,
                                                          topFrameMargin,
                                                          -rightFrameMargin,
                                                          -bottomFrameMargin);
        if (targetGeometry.width() < 1 || targetGeometry.height() < 1) {
            targetGeometry = availableGeometry;
        }

        window->setGeometry(targetGeometry);
    });
}

void applySidebarSize(QSplitter *splitter,
                      SignalControl *sidebar,
                      bool preserveCollapsed) {
    if (splitter == nullptr || sidebar == nullptr) {
        return;
    }

    if (preserveCollapsed && splitter->sizes().value(0) == 0) {
        return;
    }

    const int availableWidth = std::max(0, splitter->width() - splitter->handleWidth());
    if (availableWidth <= 0) {
        return;
    }

    int sidebarMargin = splitter->style()->pixelMetric(QStyle::PM_LayoutHorizontalSpacing, nullptr, splitter);
    if (sidebarMargin < 0) {
        sidebarMargin = 8;
    }

    const int requestedLeftWidth = sidebar->preferredSidebarWidthHint() + sidebarMargin;
    const int maxLeftWidth = std::max(1, static_cast<int>(availableWidth * 0.45));
    const int leftWidth = std::min(requestedLeftWidth, maxLeftWidth);
    splitter->setSizes({leftWidth, std::max(0, availableWidth - leftWidth)});

    if (debugLayerLayoutEnabled()) {
        const QList<int> sizes = splitter->sizes();
        std::cout << QStringLiteral(
                         "[LayerSidebarSizing] splitterWidth=%1 handleWidth=%2 available=%3 requestedLeft=%4 "
                         "chosenLeft=%5 actualSizes=%6,%7 sidebarWidth=%8 sidebarPreferred=%9")
                         .arg(splitter->width())
                         .arg(splitter->handleWidth())
                         .arg(availableWidth)
                         .arg(requestedLeftWidth)
                         .arg(leftWidth)
                         .arg(sizes.value(0, -1))
                         .arg(sizes.value(1, -1))
                         .arg(sidebar->width())
                         .arg(sidebar->preferredSidebarWidthHint())
                         .toStdString()
                  << std::endl;
    }
}

void scheduleInitialSidebarSize(QSplitter *splitter, SignalControl *sidebar) {
    if (splitter == nullptr || sidebar == nullptr) {
        return;
    }

    QPointer<SignalControl> guardedSidebar = sidebar;
    QTimer::singleShot(0, splitter, [splitter, guardedSidebar]() {
        if (guardedSidebar == nullptr) {
            return;
        }
        applySidebarSize(splitter, guardedSidebar, false);
    });
}

} // namespace

MainWindow::MainWindow() {

//    FeatureList::nodeFeaturesList.push_back(std::make_unique<NumberOfVoxels>());
//    FeatureList::nodeFeaturesList.push_back(std::make_unique<PCAValues>());
//    FeatureList::nodeFeaturesList.push_back(std::make_unique<PCARatios>());
//    FeatureList::edgeFeaturesList.push_back(std::make_unique<NumberOfVoxels>());

    graphBase = std::make_shared<GraphBase>();

    graphBase->ignoredSegmentLabels = {};
    graphBase->pWorkingSegmentsImage = nullptr;
    graphBase->pEdgesInitialSegmentsImage = nullptr;
    graphBase->colorLookUpEdgesStatus = std::unordered_map<char, QRgb>();
    graphBase->edgeStatus = std::unordered_map<dataType::MappedEdgeIdType, char>();

    graph = std::make_shared<Graph>(graphBase);
    graphBase->pGraph = graph.get();

    taskRunner = std::make_unique<TaskRunner>(this, this);
    myOrthowindow = new OrthoViewer(graphBase, taskRunner.get());

//    QString fileName = "/Volumes/Borneo/jg19/segmentation/files/160323_1/watershed4.shlat";
//    QString fileName = "/Volumes/Seagate/ManualCorrection/watershed.uilat";
//    QString fileName2 = "/Volumes/Borneo/jg19/segmentation/files/160323_1/watershed2.shlat";
//    QString fileName_dapi = "/Volumes/Borneo/jg19/segmentation/files/160323_1/160323_1_c1.shlat";
//    QString fileName_cx = "/Volumes/Borneo/jg19/segmentation/files/160323_1/160323_1_c2.shlat";
//    QString fileName_wga = "/Volumes/Borneo/jg19/segmentation/files/160323_1/160323_1_c3.shlat";
//    QString fileName = "/Users/jg19/CLionProjects/SegmentCoupler/testFiles/fine2.shlat";
//    QString fileName = "/Users/jg19/CLionProjects/SegmentCoupler/testFiles/fine.shlat";
//    QString fileName2 = "/Users/jg19/CLionProjects/SegmentCoupler/testFiles/fine2.shlat";
//    QString fileName = "/Volumes/Borneo/ET_SegmentCoupler/1ws_improved.uilat";
//    QString fileName1 = "/Users/joachimgreiner/CLionProjects/segmentcoupler/testFiles/2d_segments.tif";
//    QString fileName2 = "/Users/joachimgreiner/CLionProjects/segmentcoupler/testFiles/2d_image_Probabilities.tiff";
//    QString fileName2 = "/Users/joachimgreiner/CLionProjects/segmentcoupler/testFiles/2d_image_empty.tif";
//    QString fileName2 = "/Users/joachimgreiner/watershed0.nrrd";
//    QString fileName2 = "/Users/joachimgreiner/Downloads/newseg.nrrd";`
//    QString fileName3 = "/Users/joachimgreiner/Downloads/150416_1_c3.nrrd";
//    QString fileName2 = "/Users/joachimgreiner/Documents/wscrop.nrrd";
//    QString fileName3 = "/Users/joachimgreiner/Documents/memcrop.nrrd";
//    QString fileName = "/Volumes/Borneo/jg19/segmentation/files/160323_1/watershedSmall.shlat";
//    QString fileName = "/Users/jg19/Downloads/tomosegmemtv_osx/source/wsTest/watershedBorder.shlat";
//    QString fileName2 = "/Users/jg19/Downloads/tomosegmemtv_osx/source/wsTest/dataOffSet.uilat";
//    QString fileName2 = "/home/greinerj/CLionProjects/segmentcoupler/sampleData/Stack.nrrd";
//    QString fileName2 = "/mnt/work/tmp/seg_stack_2/prediction_combined/2024_11_08_WGA_Rabbit_stack_1_wga_MultiCut/2024_11_08_WGA_Rabbit_stack_1_wga_mc_0.075_pmap_zero.nrrd";
//    QString fileName2 = "/mnt/work/tmp/seg_stack_2/prediction_combined/2024_11_08_WGA_Rabbit_stack_1_wga_ws.nrrd";

    mySignalControl = new SignalControl(graphBase, myOrthowindow, taskRunner.get());
    selectedSegmentationAutosave = std::make_unique<SelectedSegmentationAutosave>(
        graphBase, taskRunner.get(), this, this);
    connect(mySignalControl,
            &SignalControl::selectedSegmentationChanged,
            selectedSegmentationAutosave.get(),
            &SelectedSegmentationAutosave::selectedSegmentationChanged);
    connect(mySignalControl,
            &SignalControl::selectedSegmentationSaved,
            selectedSegmentationAutosave.get(),
            &SelectedSegmentationAutosave::recordSelectedSegmentationSave);
    if (qApp != nullptr) {
        auto *quitEventFilter = new ApplicationQuitEventFilter(
            [this]() { return confirmOrDeferQuit(PendingQuit::ApplicationQuit); },
            this);
        qApp->installEventFilter(quitEventFilter);
    }
//    mySignalControl->addSegmentsGraph(fileName2);
//    mySignalControl->loadMembraneProbability(fileName2);
//    graphBase->ROI_fx = 0;d
//    graphBase->ROI_fy = 0;
//    graphBase->ROI_fz = 0;
//    graphBase->ROI_tx = 255;
//    graphBase->ROI_ty = 255;
//    graphBase->ROI_tz = 1;
//    mySignalControl->runWatershed();
//    mySignalControl->addSegmentsGraph(fileName2);
//    mySignalControl->addImage(fileName_dapi);
//    mySignalControl->addImage(fileName_wga);
//    mySignalControl->addImage(fileName_cx);
//    mySignalControl->addImage(fileName2);

//    graph.refineWithSelectedRefinementAtPosition(440, 0, 159);

    auto horizontalSplitter = new QSplitter();
    horizontalSplitter->setObjectName("WorkspaceFocusFrame");
    horizontalSplitter->addWidget(mySignalControl);
    horizontalSplitter->addWidget(myOrthowindow);
    horizontalSplitter->setCollapsible(0, true);
    horizontalSplitter->setCollapsible(1, false);
    horizontalSplitter->setStretchFactor(0, 1);
    horizontalSplitter->setStretchFactor(1, 3);
    connect(mySignalControl, &SignalControl::preferredSidebarWidthChanged, this, [this, horizontalSplitter]() {
        applySidebarSize(horizontalSplitter, mySignalControl, true);
    });

    setCentralWidget(horizontalSplitter);

    dataMenu = menuBar()->addMenu(tr("&Data"));
    loadSampleSegmentationAction = new QAction(tr("&Download Sample Dataset (100 MB)"), this);
    QMenu *exportMenu = mySignalControl->populateDataMenu(dataMenu, loadSampleSegmentationAction);
    auto *exportXYViewSeriesAction = new QAction(tr("XY View Series..."), this);
    auto *exportXZViewSeriesAction = new QAction(tr("XZ View Series..."), this);
    auto *exportYZViewSeriesAction = new QAction(tr("YZ View Series..."), this);
    auto *exportDebugInformationAction = new QAction(tr("Debug Information..."), this);
    exportXYViewSeriesAction->setObjectName(QStringLiteral("exportXYViewSeriesAction"));
    exportXZViewSeriesAction->setObjectName(QStringLiteral("exportXZViewSeriesAction"));
    exportYZViewSeriesAction->setObjectName(QStringLiteral("exportYZViewSeriesAction"));
    exportDebugInformationAction->setObjectName(QStringLiteral("exportDebugInformationAction"));
    if (exportMenu != nullptr) {
        exportMenu->addSeparator();
        exportMenu->addAction(exportXYViewSeriesAction);
        exportMenu->addAction(exportXZViewSeriesAction);
        exportMenu->addAction(exportYZViewSeriesAction);
        exportMenu->addSeparator();
        exportMenu->addAction(exportDebugInformationAction);
    }
    connect(exportXYViewSeriesAction, &QAction::triggered, this, [this]() {
        exportViewSeries(myOrthowindow != nullptr ? myOrthowindow->xy : nullptr);
    });
    connect(exportXZViewSeriesAction, &QAction::triggered, this, [this]() {
        exportViewSeries(myOrthowindow != nullptr ? myOrthowindow->xz : nullptr);
    });
    connect(exportYZViewSeriesAction, &QAction::triggered, this, [this]() {
        exportViewSeries(myOrthowindow != nullptr ? myOrthowindow->zy : nullptr);
    });
    connect(exportDebugInformationAction, &QAction::triggered,
            this, &MainWindow::exportDebugInformation);
    for (QAction *action : {exportXYViewSeriesAction,
                            exportXZViewSeriesAction,
                            exportYZViewSeriesAction,
                            exportDebugInformationAction}) {
        connect(taskRunner.get(), &TaskRunner::busyChanged, action, &QAction::setDisabled);
    }
    connect(loadSampleSegmentationAction, &QAction::triggered, this, [this]() {
        QMetaObject::invokeMethod(this, "loadSegmentationSample", Qt::QueuedConnection);
    });

    segmentationMenu = menuBar()->addMenu(tr("&Segmentation"));
    mySignalControl->populateSegmentationMenu(segmentationMenu);
    segmentationMenu->addSeparator();
    showSegmentTableAction = new QAction(tr("&Segment Feature Table"), this);
    showSegmentTableAction->setShortcut(Qt::Key_F8);
    showSegmentTableAction->setAutoRepeat(false);
    segmentationMenu->addAction(showSegmentTableAction);
    connect(showSegmentTableAction, &QAction::triggered, this, [this]() {
        if (myOrthowindow != nullptr) {
            myOrthowindow->flashShortcutLegendKey("f8");
        }
    });
    connect(showSegmentTableAction, &QAction::triggered, this, &MainWindow::showSegmentTable);
    splitSegment3DAction = new QAction(tr("Split Segment in 3D..."), this);
    segmentationMenu->addAction(splitSegment3DAction);
    connect(splitSegment3DAction, &QAction::triggered, this, &MainWindow::arm3DSegmentSplit);

    viewMenu = menuBar()->addMenu(tr("&View"));
    auto *renderOrderAction = new QAction(tr("&Render Order..."), this);
    viewMenu->addAction(renderOrderAction);
    connect(renderOrderAction, &QAction::triggered, this, &MainWindow::showLayerRenderOrder);

    settingsMenu = menuBar()->addMenu(tr("&Settings"));
    QAction *nonOverlappingTransferSettingsAction =
        settingsMenu->addAction(tr("Non-Overlapping Transfer…"));
    connect(nonOverlappingTransferSettingsAction, &QAction::triggered,
            mySignalControl, &SignalControl::showNonOverlappingTransferSettings);
    connect(taskRunner.get(), &TaskRunner::busyChanged,
            nonOverlappingTransferSettingsAction, &QAction::setDisabled);
    voxelSpacingAction = new QAction(tr("Voxel Spacing..."), this);
    settingsMenu->addAction(voxelSpacingAction);
    connect(voxelSpacingAction, &QAction::triggered, this, &MainWindow::showVoxelSpacingSettings);
    connect(taskRunner.get(), &TaskRunner::busyChanged, voxelSpacingAction, &QAction::setDisabled);
    connect(settingsMenu, &QMenu::aboutToShow, this, [this]() {
        voxelSpacingAction->setEnabled(
            taskRunner != nullptr && !taskRunner->isBusy()
            && mySignalControl != nullptr
            && mySignalControl->voxelSpacing().has_value());
    });
    settingsMenu->addSeparator();
    QMenu *morphologyMenu = settingsMenu->addMenu(tr("Morphology Parameters"));
    QAction *setClosingRadiusAction = new QAction(tr("Set Closing Radius"), this);
    morphologyMenu->addAction(setClosingRadiusAction);
    connect(setClosingRadiusAction, &QAction::triggered, this, [this]() {
        const int currentRadius = myOrthowindow != nullptr && myOrthowindow->xy != nullptr
                                      ? myOrthowindow->xy->getClosingRadius()
                                      : 8;
        const int radius = QInputDialog::getInt(
            this,
            tr("Closing Radius"),
            tr("Radius for the fill/close action (F):"),
            currentRadius,
            0,
            100);
        if (myOrthowindow != nullptr) {
            myOrthowindow->setMorphologyClosingRadius(radius);
        }
    });

    QAction *setOpeningRadiusAction = new QAction(tr("Set Opening Radius"), this);
    morphologyMenu->addAction(setOpeningRadiusAction);
    connect(setOpeningRadiusAction, &QAction::triggered, this, [this]() {
        const int currentRadius = myOrthowindow != nullptr && myOrthowindow->xy != nullptr
                                      ? myOrthowindow->xy->getOpeningRadius()
                                      : 3;
        const int radius = QInputDialog::getInt(
            this,
            tr("Opening Radius"),
            tr("Radius for the open action (G):"),
            currentRadius,
            0,
            100);
        if (myOrthowindow != nullptr) {
            myOrthowindow->setMorphologyOpeningRadius(radius);
        }
    });

    QAction *setDilationRadiusAction = new QAction(tr("Set Dilation Radius"), this);
    morphologyMenu->addAction(setDilationRadiusAction);
    connect(setDilationRadiusAction, &QAction::triggered, this, [this]() {
        const int currentRadius = myOrthowindow != nullptr && myOrthowindow->xy != nullptr
                                      ? myOrthowindow->xy->getDilationRadius()
                                      : 1;
        const int radius = QInputDialog::getInt(
            this,
            tr("Dilation Radius"),
            tr("Radius for the dilate action (J):"),
            currentRadius,
            0,
            100);
        if (myOrthowindow != nullptr) {
            myOrthowindow->setMorphologyDilationRadius(radius);
        }
    });

    QAction *setErosionRadiusAction = new QAction(tr("Set Erosion Radius"), this);
    morphologyMenu->addAction(setErosionRadiusAction);
    connect(setErosionRadiusAction, &QAction::triggered, this, [this]() {
        const int currentRadius = myOrthowindow != nullptr && myOrthowindow->xy != nullptr
                                      ? myOrthowindow->xy->getErosionRadius()
                                      : 1;
        const int radius = QInputDialog::getInt(
            this,
            tr("Erosion Radius"),
            tr("Radius for the erode action (K):"),
            currentRadius,
            0,
            100);
        if (myOrthowindow != nullptr) {
            myOrthowindow->setMorphologyErosionRadius(radius);
        }
    });

    settingsMenu->addSeparator();
    QAction *useSelectedSegmentationFor3DViewsAction =
        new QAction(tr("Use Selected Segmentation For 3D Views/Cuts"), this);
    useSelectedSegmentationFor3DViewsAction->setCheckable(true);
    useSelectedSegmentationFor3DViewsAction->setChecked(graphBase->useSelectedSegmentationFor3DView);
    settingsMenu->addAction(useSelectedSegmentationFor3DViewsAction);
    connect(useSelectedSegmentationFor3DViewsAction, &QAction::toggled, this, [this](bool checked) {
        graphBase->useSelectedSegmentationFor3DView = checked;
        update3DSegmentSplitActionState();
    });
    settingsMenu->addSeparator();
    QAction *imageNormalizationSettingsAction =
        new QAction(tr("Image Normalization..."), this);
    settingsMenu->addAction(imageNormalizationSettingsAction);
    connect(imageNormalizationSettingsAction, &QAction::triggered, this, [this]() {
        ImageNormalizationSettingsDialog dialog(this);
        dialog.exec();
    });

    recoverySettingsAction = new QAction(tr("Recovery..."), this);
    settingsMenu->addAction(recoverySettingsAction);
    connect(recoverySettingsAction,
            &QAction::triggered,
            this,
            &MainWindow::showRecoverySettings);
    connect(taskRunner.get(),
            &TaskRunner::busyChanged,
            recoverySettingsAction,
            &QAction::setDisabled);

    QAction *loggingSettingsAction = new QAction(tr("Logging..."), this);
    settingsMenu->addAction(loggingSettingsAction);
    connect(loggingSettingsAction, &QAction::triggered, this, &MainWindow::showLoggingSettings);

    auto *graphicsSettingsAction = settingsMenu->addAction(tr("Graphics..."));
    connect(graphicsSettingsAction, &QAction::triggered, this, [this]() {
        graphicsSettings::showDialog(this);
    });


    viewMenu->addSeparator();
    QAction *openGoToCoordinatesAction = new QAction(tr("&Go to Coordinates"), this);
    openGoToCoordinatesAction->setShortcut(Qt::Key_F9);
    openGoToCoordinatesAction->setAutoRepeat(false);
    viewMenu->addAction(openGoToCoordinatesAction);
    connect(openGoToCoordinatesAction, &QAction::triggered, this, [this]() {
        if (myOrthowindow != nullptr) {
            myOrthowindow->flashShortcutLegendKey("f9");
        }
    });
    connect(openGoToCoordinatesAction, &QAction::triggered, this, [this]() {
//        open q box for three integers
        QDialog dialog(this);
        dialog.setWindowTitle("Go to Coordinates");
        QFormLayout form(&dialog);
        form.addRow(new QLabel("X:"));
        QLineEdit xEdit;
        form.addRow(&xEdit);
        form.addRow(new QLabel("Y:"));
        QLineEdit yEdit;
        form.addRow(&yEdit);
        form.addRow(new QLabel("Z:"));
        QLineEdit zEdit;
        form.addRow(&zEdit);

        QDialogButtonBox buttonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal, &dialog);
        form.addRow(&buttonBox);
        QObject::connect(&buttonBox, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(&buttonBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        QObject::connect(&dialog, &QDialog::accepted, &dialog, &QDialog::deleteLater);

        if (dialog.exec() == QDialog::Accepted) {
            int x = xEdit.text().toInt();
            int y = yEdit.text().toInt();
            int z = zEdit.text().toInt();
            SP_LOG_INFO("viewer.interaction", QStringLiteral("Go to coordinates x=%1 y=%2 z=%3").arg(x).arg(y).arg(z));
            if(myOrthowindow->xy->isSliceIndexValid(z)) {
                myOrthowindow->xy->setSliceIndex(z);
            }
            if (myOrthowindow->xz->isSliceIndexValid(y)) {
                myOrthowindow->xz->setSliceIndex(y);
            }
            if (myOrthowindow->zy->isSliceIndexValid(x)) {
                myOrthowindow->zy->setSliceIndex(x);
            }
        }
    });

    QAction *openGoToLabelAction = new QAction(tr("&Go to Label ID"), this);
    openGoToLabelAction->setShortcut(Qt::Key_F10);
    openGoToLabelAction->setAutoRepeat(false);
    viewMenu->addAction(openGoToLabelAction);
    connect(openGoToLabelAction, &QAction::triggered, this, [this]() {
        if (myOrthowindow != nullptr) {
            myOrthowindow->flashShortcutLegendKey("f10");
        }
    });
    connect(openGoToLabelAction, &QAction::triggered, this, [this]() {
        if (graphBase->pSelectedSegmentation == nullptr) {
            SP_LOG_WARNING("segmentation", QStringLiteral("Go to label requested without a selected segmentation"));
            return;
        }
        QDialog dialog(this);
        dialog.setWindowTitle("Go to Label ID");
        QFormLayout form(&dialog);
        form.addRow(new QLabel("Label ID:"));
        QLineEdit labelEdit;
        form.addRow(&labelEdit);

        QDialogButtonBox buttonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal, &dialog);
        form.addRow(&buttonBox);
        QObject::connect(&buttonBox, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(&buttonBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        QObject::connect(&dialog, &QDialog::accepted, &dialog, &QDialog::deleteLater);

        if (dialog.exec() == QDialog::Accepted) {
            int label = labelEdit.text().toInt();
            SP_LOG_INFO("viewer.interaction", QStringLiteral("Go to label id=%1").arg(label));
            std::vector<itk::Index<3>> indices;
            graphBase->pSelectedSegmentation->forEachRun([&](auto index, std::size_t length, auto value) {
                if (value != label) return;
                for (std::size_t x = 0; x < length; ++x, ++index[0]) indices.push_back(index);
            });

            if (indices.empty()) {
                SP_LOG_WARNING("segmentation", QStringLiteral("Requested label id=%1 was not found in the selected segmentation").arg(label));
                return;
            }

//           calculate center of gravity
            itk::Index<3> index = {0, 0, 0};
            for (auto idx : indices) {
                index[0] += idx[0];
                index[1] += idx[1];
                index[2] += idx[2];
            }
            index[0] /= indices.size();
            index[1] /= indices.size();
            index[2] /= indices.size();
            SP_LOG_DEBUG("segmentation", QStringLiteral("Label id=%1 centroidApprox=%2,%3,%4").arg(label).arg(index[0]).arg(index[1]).arg(index[2]));

//           go to index that is closest
            auto closest_index = indices[0];
            double min_dist = std::numeric_limits<double>::max();
            for (auto idx : indices) {
                double dist = std::sqrt(std::pow(idx[0] - index[0], 2) + std::pow(idx[1] - index[1], 2) + std::pow(idx[2] - index[2], 2));
                if (dist < min_dist) {
                    min_dist = dist;
                    closest_index = idx;
                }
            }

            index = closest_index;

            SP_LOG_INFO("viewer.interaction", QStringLiteral("Navigating to label id=%1 at %2,%3,%4").arg(label).arg(index[0]).arg(index[1]).arg(index[2]));
            if(myOrthowindow->xy->isSliceIndexValid(index[2])) {
                myOrthowindow->xy->setSliceIndex(index[2]);
            }
            if (myOrthowindow->xz->isSliceIndexValid(index[1])) {
                myOrthowindow->xz->setSliceIndex(index[1]);
            }
            if (myOrthowindow->zy->isSliceIndexValid(index[0])) {
                myOrthowindow->zy->setSliceIndex(index[0]);
            }
            myOrthowindow->centerViewportsToXYZImageSpace(index[0], index[1], index[2]);
        }

    }
    );
    helpMenu = menuBar()->addMenu(tr("&Help"));
    openHotkeysAction = new QAction(tr("&Keyboard Shortcuts..."), this);
    openHotkeysAction->setShortcut(Qt::Key_F1);
    openHotkeysAction->setAutoRepeat(false);
    helpMenu->addAction(openHotkeysAction);
    connect(openHotkeysAction, &QAction::triggered, this, [this]() {
        if (myOrthowindow != nullptr) {
            myOrthowindow->flashShortcutLegendKey("f1");
        }
    });
    connect(openHotkeysAction, &QAction::triggered, this, &MainWindow::showHotkeys);
    auto *citeAction = helpMenu->addAction(tr("Cite SegmentPuzzler…"));
    connect(citeAction, &QAction::triggered, this, &MainWindow::showCitation);
    auto *aboutAction = new QAction(tr("About SegmentPuzzler"), this);
    aboutAction->setMenuRole(QAction::AboutRole);
    helpMenu->addAction(aboutAction);
    connect(aboutAction, &QAction::triggered, this, [this]() {
        if (!aboutDialog) {
            aboutDialog = new AboutDialog(this);
            connect(aboutDialog, &AboutDialog::citationRequested, this, &MainWindow::showCitation);
        }
        aboutDialog->show();
        aboutDialog->raise();
        aboutDialog->activateWindow();
    });
    connect(myOrthowindow, &OrthoViewer::sendStatusMessage, this, &MainWindow::receiveStatusMessage);

    noteStore = new segment_puzzler::notes::NoteStore(this);
    if (selectedSegmentationAutosave != nullptr) {
        noteStore->setRecoveryEnabled(selectedSegmentationAutosave->currentSettings().enabled);
    }
    connect(noteStore, &segment_puzzler::notes::NoteStore::recoverySaved,
            this, [](const QString &path) {
                SP_LOG_INFO("recovery", QStringLiteral("Saved notes recovery to %1").arg(path));
            });
    // Deliver recovery errors after the action's own success message.
    connect(noteStore, &segment_puzzler::notes::NoteStore::recoveryFailed,
            this, [this](const QString &error) {
                SP_LOG_ERROR("recovery", QStringLiteral("Notes recovery failed: %1").arg(error));
                myOrthowindow->receiveStatusMessage(tr("Notes recovery failed: %1").arg(error), 5000);
            }, Qt::QueuedConnection);
    myOrthowindow->setNotesEnabled(true);
    connect(myOrthowindow, &OrthoViewer::notePlacementRequested,
            this, &MainWindow::handleNotePlacementRequested);
    connect(myOrthowindow, &OrthoViewer::signalsChanged,
            this, [this]() {
                const QString refPath = mySignalControl->referenceSourcePath();
                noteStore->setRecoveryStem(refPath.isEmpty() ? QString() : export_path_utils::sourceStem(refPath));
                syncNotePinsToViewer();
            });
    connect(noteStore, &segment_puzzler::notes::NoteStore::notesChanged,
            this, [this]() {
                discardNotesQuitConfirmed = false;
                syncNotePinsToViewer();
            });
    connect(mySignalControl, &SignalControl::selectedSegmentationChanged,
            this, &MainWindow::syncNotePinsToViewer);

    viewMenu->addSeparator();
    auto *showNotesAction = viewMenu->addAction(tr("&Notes..."));
    showNotesAction->setShortcut(Qt::Key_F6);
    showNotesAction->setAutoRepeat(false);
    connect(showNotesAction, &QAction::triggered, this, [this]() {
        if (myOrthowindow != nullptr) {
            myOrthowindow->flashShortcutLegendKey("f6");
        }
        showNotesDialog();
    });

    toggleShowNotePinsAction = viewMenu->addAction(tr("Show Note Pins"));
    toggleShowNotePinsAction->setShortcut(Qt::Key_F5);
    toggleShowNotePinsAction->setAutoRepeat(false);
    toggleShowNotePinsAction->setCheckable(true);
    toggleShowNotePinsAction->setChecked(true);
    connect(toggleShowNotePinsAction, &QAction::toggled, myOrthowindow, &OrthoViewer::setNotesVisible);
    connect(toggleShowNotePinsAction, &QAction::triggered, this, [this]() {
        myOrthowindow->flashShortcutLegendKey("f5");
    });

    QAction *loadNotesAction = viewMenu->addAction(tr("Load Notes..."));
    connect(loadNotesAction, &QAction::triggered, this, [this]() { loadNotes(); });

    QAction *saveNotesAction = viewMenu->addAction(tr("Save Notes..."));
    connect(saveNotesAction, &QAction::triggered, this, [this]() { saveNotes(); });

    auto *viewerInputStatus = new QLabel(this);
    viewerInputStatus->setContentsMargins(6, 0, 6, 0);
    statusBar()->addPermanentWidget(viewerInputStatus);
    const auto updateViewerInputStatus = [this, horizontalSplitter, viewerInputStatus](bool active) {
        const QString color = active ? QStringLiteral("#55c26a") : QStringLiteral("#e5a84b");
        horizontalSplitter->setStyleSheet(QStringLiteral(
                "QSplitter#WorkspaceFocusFrame { border: 2px solid %1; }").arg(color));
        viewerInputStatus->setText(active
                ? tr("viewer active")
                : tr("viewer inactive (click viewer)"));
        viewerInputStatus->setStyleSheet(
                QStringLiteral("QLabel { color: %1; font-weight: 600; }").arg(color));
        viewerInputStatus->setToolTip(active
                ? tr("The orthoviews receive keyboard shortcuts.")
                : tr("Click an orthoview to direct keyboard shortcuts to it."));
    };
    connect(myOrthowindow, &OrthoViewer::viewerInputFocusChanged,
            this, updateViewerInputStatus);
    updateViewerInputStatus(myOrthowindow->hasViewerInputFocus());

    connect(taskRunner.get(), &TaskRunner::busyChanged, loadSampleSegmentationAction, &QAction::setDisabled);
    connect(taskRunner.get(), &TaskRunner::busyChanged, renderOrderAction, &QAction::setDisabled);
    connect(taskRunner.get(), &TaskRunner::busyChanged, this, [this]() { update3DSegmentSplitActionState(); });
    connect(taskRunner.get(), &TaskRunner::busyChanged, this, [this](bool busy) {
        if (!busy && pendingQuit != PendingQuit::None) {
            QTimer::singleShot(0, this, [this]() { continuePendingQuit(); });
        }
    }, Qt::QueuedConnection);
    connect(segmentationMenu, &QMenu::aboutToShow, this, &MainWindow::update3DSegmentSplitActionState);
    installInitialFileDropHandling();
    update3DSegmentSplitActionState();

    // Title-bar system stats (CPU + RAM + swap), updated every 500 ms.
    windowStats::setupWindowTitleStatsTimer(this, "SegmentPuzzler");

    showWindowWithinAvailableScreen(this);
    scheduleInitialSidebarSize(horizontalSplitter, mySignalControl);
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (!confirmOrDeferQuit(PendingQuit::WindowClose)) {
        event->ignore();
        return;
    }

    QMainWindow::closeEvent(event);
}

bool MainWindow::confirmOrDeferQuit(PendingQuit requestedQuit) {
    if (!quitApproved && !discardNotesQuitConfirmed
        && noteStore != nullptr && noteStore->isDirty()) {
        if (!confirmDiscardUnsavedNotes(tr("quitting"))) {
            pendingQuit = PendingQuit::None;
            discardQuitConfirmed = false;
            return false;
        }
        discardNotesQuitConfirmed = noteStore->isDirty();
    }

    const bool hasUnsavedSegs = selectedSegmentationAutosave != nullptr
        && selectedSegmentationAutosave->hasUnsavedSegmentations();
    if (!quitApproved && hasUnsavedSegs && !discardQuitConfirmed) {
        QMessageBox confirmation(this);
        confirmation.setIcon(QMessageBox::Warning);
        confirmation.setWindowTitle(tr("Unsaved Segmentations"));
        confirmation.setText(
            tr("One or more segmentations have unsaved changes."));
        confirmation.setInformativeText(
            selectedSegmentationAutosave->hasUnsavedRecovery()
                ? tr("Discarding them will also delete their recovery files.")
                : tr("Discarding them will permanently lose the unsaved changes."));
        auto *discardButton = confirmation.addButton(
            tr("Discard and Quit"), QMessageBox::DestructiveRole);
        auto *cancelButton = confirmation.addButton(QMessageBox::Cancel);
        confirmation.setDefaultButton(cancelButton);
        confirmation.setEscapeButton(cancelButton);
        confirmation.exec();
        if (confirmation.clickedButton() != discardButton) {
            pendingQuit = PendingQuit::None;
            discardNotesQuitConfirmed = false;
            return false;
        }
        discardQuitConfirmed = true;
    }

    if (selectedSegmentationAutosave != nullptr
        && selectedSegmentationAutosave->isWriteInProgress()) {
        pendingQuit = requestedQuit;
        statusBar()->showMessage(tr("Finishing segmentation recovery save..."));
        return false;
    }

    if (!quitApproved) {
        if (discardNotesQuitConfirmed && noteStore != nullptr && noteStore->hasUnsavedRecovery()) {
            if (!noteStore->discardRecoveryFile()) {
                pendingQuit = PendingQuit::None;
                discardQuitConfirmed = false;
                discardNotesQuitConfirmed = false;
                QMessageBox::warning(
                    this,
                    tr("Could Not Delete Recovery"),
                    tr("The notes recovery file could not be deleted. "
                       "The application will remain open to preserve it."));
                return false;
            }
        }
        if (hasUnsavedSegs && !selectedSegmentationAutosave->discardUnsavedRecoveries()) {
            pendingQuit = PendingQuit::None;
            discardQuitConfirmed = false;
            discardNotesQuitConfirmed = false;
            if (noteStore != nullptr && noteStore->isDirty()) {
                noteStore->refreshRecovery();
            }
            QMessageBox::warning(
                this,
                tr("Could Not Delete Recovery"),
                tr("At least one recovery file could not be deleted. "
                   "The application will remain open to preserve it."));
            return false;
        }
        quitApproved = true;
    }

    pendingQuit = PendingQuit::None;
    if (selectedSegmentationAutosave != nullptr) {
        selectedSegmentationAutosave->cleanup();
    }
    return true;
}

void MainWindow::continuePendingQuit() {
    const PendingQuit requestedQuit = pendingQuit;
    pendingQuit = PendingQuit::None;
    if (requestedQuit == PendingQuit::ApplicationQuit) {
        QCoreApplication::quit();
    } else if (requestedQuit == PendingQuit::WindowClose) {
        close();
    }
}

void MainWindow::installInitialFileDropHandling() {
    // The main app window owns generic file drag-and-drop. We install it once
    // for the initial widget tree here and intentionally leave the watershed
    // workflow window out of this mechanism.
    registerDropTarget(this);
    const auto widgets = findChildren<QWidget *>();
    for (QWidget *widget : widgets) {
        registerDropTarget(widget);
    }
}

void MainWindow::registerDropTarget(QWidget *widget) {
    if (widget == nullptr) {
        return;
    }

    widget->setAcceptDrops(true);
    widget->installEventFilter(this);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event) {
    if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
        auto *dropLikeEvent = static_cast<QDropEvent *>(event);
        if (!localFilesFromMimeData(dropLikeEvent->mimeData()).isEmpty()) {
            dropLikeEvent->acceptProposedAction();
            return true;
        }
    }

    if (event->type() == QEvent::Drop) {
        auto *dropEvent = static_cast<QDropEvent *>(event);
        const QStringList fileNames = localFilesFromMimeData(dropEvent->mimeData());
        if (fileNames.isEmpty()) {
            return QMainWindow::eventFilter(watched, event);
        }

        // Local-file drops are intentionally consumed at the main-window level.
        // Child widgets inside this window should use this shared path instead
        // of implementing their own file-drop behavior.
        auto *signalControl = mySignalControl;
        QTimer::singleShot(0, signalControl, [signalControl, fileNames]() {
            signalControl->handleDroppedFiles(fileNames);
        });
        dropEvent->acceptProposedAction();
        return true;
    }

    return QMainWindow::eventFilter(watched, event);
}


#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QEventLoop>
#include <QStandardPaths>
#include <QDir>
#include <QElapsedTimer>


#include <QSslSocket>
#include <QLoggingCategory>
#include <QProgressDialog>

#include <functional>

namespace {

constexpr int sampleDownloadCount = 4;
constexpr int sampleDownloadProgressResolution = 1000;
constexpr qint64 sampleDownloadCachedAnimationDurationMs = 150;

using DownloadProgressCallback = std::function<void(const QString&, int, int, qint64, qint64)>;

enum class SampleDownloadResultType {
    Failed,
    Downloaded,
    Cached
};

struct SampleDownloadResult {
    QString filePath;
    SampleDownloadResultType type = SampleDownloadResultType::Failed;
};

void setSampleDownloadDialogState(QProgressDialog *progressDialog,
                                  const QString &actionLabel,
                                  const QString &fileLabel,
                                  int fileIndex,
                                  int totalFiles,
                                  int value) {
    if (progressDialog == nullptr) {
        return;
    }

    progressDialog->setLabelText(QString("%1 (%2/%3): %4")
                                         .arg(actionLabel)
                                         .arg(fileIndex + 1)
                                         .arg(totalFiles)
                                         .arg(fileLabel));
    progressDialog->setRange(0, totalFiles * sampleDownloadProgressResolution);
    progressDialog->setValue(value);
    progressDialog->repaint();
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
}

void animateSampleDownloadProgress(QProgressDialog *progressDialog,
                                   const QString &actionLabel,
                                   const QString &fileLabel,
                                   int fileIndex,
                                   int totalFiles,
                                   int startValue,
                                   int endValue,
                                   qint64 durationMs) {
    if (progressDialog == nullptr) {
        return;
    }

    if (endValue <= startValue || durationMs <= 0) {
        setSampleDownloadDialogState(progressDialog, actionLabel, fileLabel, fileIndex, totalFiles, endValue);
        return;
    }

    QElapsedTimer timer;
    timer.start();

    while (timer.elapsed() < durationMs) {
        const double progress = static_cast<double>(timer.elapsed()) / static_cast<double>(durationMs);
        const int value = startValue + static_cast<int>((endValue - startValue) * progress);
        setSampleDownloadDialogState(progressDialog, actionLabel, fileLabel, fileIndex, totalFiles, value);
    }

    setSampleDownloadDialogState(progressDialog, actionLabel, fileLabel, fileIndex, totalFiles, endValue);
}

void updateSampleDownloadProgress(QProgressDialog *progressDialog,
                                  const QString &fileLabel,
                                  int fileIndex,
                                  int totalFiles,
                                  qint64 bytesReceived,
                                  qint64 bytesTotal) {
    if (progressDialog == nullptr) {
        return;
    }

    int value = fileIndex * sampleDownloadProgressResolution;
    if (bytesTotal > 0) {
        double progress = static_cast<double>(bytesReceived) / static_cast<double>(bytesTotal);
        if (progress < 0.0) {
            progress = 0.0;
        }
        if (progress > 1.0) {
            progress = 1.0;
        }
        value += static_cast<int>(progress * sampleDownloadProgressResolution);
    }

    setSampleDownloadDialogState(progressDialog, "Downloading sample dataset", fileLabel, fileIndex, totalFiles, value);
}

void markSampleDownloadComplete(QProgressDialog *progressDialog,
                                const QString &fileLabel,
                                int fileIndex,
                                int totalFiles,
                                bool isCached) {
    if (progressDialog == nullptr) {
        return;
    }

    const int startValue = progressDialog->value();
    const int endValue = (fileIndex + 1) * sampleDownloadProgressResolution;

    if (isCached) {
        animateSampleDownloadProgress(progressDialog,
                                      "Using cached sample dataset",
                                      fileLabel,
                                      fileIndex,
                                      totalFiles,
                                      startValue,
                                      endValue,
                                      sampleDownloadCachedAnimationDurationMs);
        return;
    }

    setSampleDownloadDialogState(progressDialog,
                                 "Downloading sample dataset",
                                 fileLabel,
                                 fileIndex,
                                 totalFiles,
                                 endValue);
}

} // namespace

SampleDownloadResult downloadFile(const QString &url_to_download,
                                  const QString &outputFilePath,
                                  const QString &fileLabel,
                                  int fileIndex,
                                  int totalFiles,
                                  const DownloadProgressCallback &progressCallback) {
    QNetworkAccessManager manager;
    QUrl qurl(url_to_download);
    QNetworkRequest request(qurl);

    if (QFile::exists(outputFilePath)) {
        SP_LOG_INFO("network", QStringLiteral("Sample file already cached at %1").arg(outputFilePath));
        return {outputFilePath, SampleDownloadResultType::Cached};
    }

    int redirectCount = 0;
    const int maxRedirects = 5;

    if (progressCallback) {
        progressCallback(fileLabel, fileIndex, totalFiles, 0, 0);
    }

    while (redirectCount < maxRedirects) {
        QNetworkReply *reply = manager.get(request);

        QObject::connect(reply,
                         &QNetworkReply::downloadProgress,
                         [progressCallback, fileLabel, fileIndex, totalFiles](qint64 bytesReceived, qint64 bytesTotal) {
                             if (progressCallback) {
                                 progressCallback(fileLabel, fileIndex, totalFiles, bytesReceived, bytesTotal);
                             }
                         });

        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        loop.exec(); // Wait for the request to complete

        if (reply->error() != QNetworkReply::NoError) {
            SP_LOG_ERROR("network", QStringLiteral("Sample download failed: %1").arg(reply->errorString()));
            reply->deleteLater();
            return {};
        }

        QVariant redirection = reply->attribute(QNetworkRequest::RedirectionTargetAttribute);
        if (redirection.isValid()) {
            QUrl newUrl = redirection.toUrl();
            if (newUrl.isRelative()) {
                newUrl = request.url().resolved(newUrl);
            }
            SP_LOG_INFO("network", QStringLiteral("Following sample download redirect to %1").arg(newUrl.toString()));
            request.setUrl(newUrl);
            reply->deleteLater();
            redirectCount++;
            if (progressCallback) {
                progressCallback(fileLabel, fileIndex, totalFiles, 0, 0);
            }
            continue; // Follow the redirect
        }

        QByteArray data = reply->readAll();
        reply->deleteLater();

        if (data.isEmpty()) {
            SP_LOG_WARNING("network", QStringLiteral("Sample download produced no data after redirects"));
            return {};
        }

        QFile file(outputFilePath);
        if (!file.open(QIODevice::WriteOnly)) {
            SP_LOG_ERROR("io", QStringLiteral("Failed to open sample download target %1").arg(outputFilePath));
            return {};
        }

        file.write(data);
        file.close();

        SP_LOG_INFO("network", QStringLiteral("Downloaded sample file to %1").arg(outputFilePath));
        if (progressCallback) {
            progressCallback(fileLabel, fileIndex, totalFiles, 1, 1);
        }
        return {outputFilePath, SampleDownloadResultType::Downloaded};
    }

    SP_LOG_ERROR("network", QStringLiteral("Sample download aborted because it exceeded the redirect limit"));
    return {};
};



std::tuple<QString, QString, QString, QString> downloadFiles(QProgressDialog *progressDialog) {

    QLoggingCategory::setFilterRules(QStringLiteral("qt.network.ssl.warning=true\n"
                                                    "qt.network.ssl.debug=true\n"));

    QString tempDir = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    if (tempDir.isEmpty()) {
        SP_LOG_ERROR("io", QStringLiteral("Failed to retrieve the temporary directory path for the sample download"));
        return std::make_tuple("", "", "", "");
    }


    QDir dir(tempDir);
    if (!dir.exists()) {
        if (!dir.mkpath(".")) {
            SP_LOG_ERROR("io", QStringLiteral("Failed to create the temporary directory %1").arg(tempDir));
            return std::make_tuple("", "", "", "");
        }
    }

    QString outputFilePathMC = QDir(tempDir).filePath("Watershed_MC.tif");
    QString outputFilePathWGA = QDir(tempDir).filePath("WGA.nrrd");
    QString outputFilePathRefinement = QDir(tempDir).filePath("Watershed.nrrd");
    QString outputFilePathBnd = QDir(tempDir).filePath("BoundaryPrediction.tif");

    const bool downloadRequired = !QFile::exists(outputFilePathMC) ||
                                  !QFile::exists(outputFilePathWGA) ||
                                  !QFile::exists(outputFilePathRefinement) ||
                                  !QFile::exists(outputFilePathBnd);
    if (downloadRequired) {
        const bool supportsSsl = QSslSocket::supportsSsl();
        SP_LOG_INFO("network", QStringLiteral("QSslSocket supportsSsl=%1 buildVersion=%2 runtimeVersion=%3")
            .arg(supportsSsl)
            .arg(QSslSocket::sslLibraryBuildVersionString())
            .arg(QSslSocket::sslLibraryVersionString()));
        if (!supportsSsl) {
            SP_LOG_ERROR("network",
                         QStringLiteral("Sample download unavailable because no functional TLS backend was found"));
            return std::make_tuple("", "", "", "");
        }
    }

    QString url_segments_mc = "https://drive.google.com/uc?export=download&id=18VtLYTFA0EVa_JLOVoSmXPjDJrW0Ievr";
    QString url_segments_wga = "https://drive.google.com/uc?export=download&id=1pd6ybdzrQFdgpANKweNG7hB7i1diOgxC";
    QString url_segments_ws = "https://drive.google.com/uc?export=download&id=1x_QYEfPRNrTWlwHRUMI9jFKh1xyWw39Y";
    QString url_segments_bnd = "https://drive.google.com/uc?export=download&id=1YMFz84x8_E4OVh74ABn8j2pcpGXKtu8r";

    if (progressDialog != nullptr) {
        progressDialog->setRange(0, sampleDownloadCount * sampleDownloadProgressResolution);
        progressDialog->setValue(0);
    }

    const DownloadProgressCallback progressCallback = [progressDialog](const QString &fileLabel,
                                                                       int fileIndex,
                                                                       int totalFiles,
                                                                       qint64 bytesReceived,
                                                                       qint64 bytesTotal) {
        updateSampleDownloadProgress(progressDialog, fileLabel, fileIndex, totalFiles, bytesReceived, bytesTotal);
    };

    SampleDownloadResult downloadedMC = downloadFile(url_segments_mc,
                                                     outputFilePathMC,
                                                     "Watershed_MC.tif",
                                                     0,
                                                     sampleDownloadCount,
                                                     progressCallback);
    if (!downloadedMC.filePath.isEmpty()) {
        markSampleDownloadComplete(progressDialog,
                                   "Watershed_MC.tif",
                                   0,
                                   sampleDownloadCount,
                                   downloadedMC.type == SampleDownloadResultType::Cached);
    }

    SampleDownloadResult downloadedWGA = downloadFile(url_segments_wga,
                                                      outputFilePathWGA,
                                                      "WGA.nrrd",
                                                      1,
                                                      sampleDownloadCount,
                                                      progressCallback);
    if (!downloadedWGA.filePath.isEmpty()) {
        markSampleDownloadComplete(progressDialog,
                                   "WGA.nrrd",
                                   1,
                                   sampleDownloadCount,
                                   downloadedWGA.type == SampleDownloadResultType::Cached);
    }

    SampleDownloadResult downloadedRefinement = downloadFile(url_segments_ws,
                                                     outputFilePathRefinement,
                                                     "Watershed.nrrd",
                                                     2,
                                                     sampleDownloadCount,
                                                     progressCallback);
    if (!downloadedRefinement.filePath.isEmpty()) {
        markSampleDownloadComplete(progressDialog,
                                   "Watershed.nrrd",
                                   2,
                                   sampleDownloadCount,
                                   downloadedRefinement.type == SampleDownloadResultType::Cached);
    }

    SampleDownloadResult downloadedBnd = downloadFile(url_segments_bnd,
                                                      outputFilePathBnd,
                                                      "BoundaryPrediction.tif",
                                                      3,
                                                      sampleDownloadCount,
                                                      progressCallback);
    if (!downloadedBnd.filePath.isEmpty()) {
        markSampleDownloadComplete(progressDialog,
                                   "BoundaryPrediction.tif",
                                   3,
                                   sampleDownloadCount,
                                   downloadedBnd.type == SampleDownloadResultType::Cached);
    }

    return std::make_tuple(downloadedMC.filePath,
                           downloadedWGA.filePath,
                           downloadedRefinement.filePath,
                           downloadedBnd.filePath);
}



void MainWindow::loadSegmentationSample() {
    if (mySignalControl->hasWorkingSegments()) {
        QMessageBox msgBox;
        msgBox.setText("Supervoxels are already loaded, please restart SegmentPuzzler for a new project.");
        msgBox.exec();
        return;
    }
//
//    QString appDirPath = QCoreApplication::applicationDirPath();
//    QString pathToSampleSegmentation = appDirPath + "/../../sampleData/Stack.nrrd";
//    QString alternativePathToSampleSegmentation = appDirPath + "/sampleData/Stack.nrrd";
//    QString alternativePathToSampleSegmentation_2 = appDirPath + "/../Resources/sampleData/Stack.nrrd";
////    pathToSampleSegmentation = downloadFiles();
//
//
//    std::cout << appDirPath.toStdString() << std::endl;
//    if (utils::check_if_file_exists(pathToSampleSegmentation)){
//        graph->receiveBackgroundIdStrategy("backgroundIsHighestId");
//        mySignalControl->addSegmentsGraph(pathToSampleSegmentation);
//    } else if (utils::check_if_file_exists(alternativePathToSampleSegmentation)){
//        graph->receiveBackgroundIdStrategy("backgroundIsHighestId");
//        mySignalControl->addSegmentsGraph(alternativePathToSampleSegmentation);
//    } else if (utils::check_if_file_exists(alternativePathToSampleSegmentation_2)){
//        graph->receiveBackgroundIdStrategy("backgroundIsHighestId");
//        mySignalControl->addSegmentsGraph(alternativePathToSampleSegmentation_2);
//    } else {
//        std::cout << "Couldn't find sample data at: " << pathToSampleSegmentation.toStdString() << std::endl;
//        std::cout << "Couldn't find sample data at: " << alternativePathToSampleSegmentation.toStdString() << std::endl;
//        std::cout << "Couldn't find sample data at: " << alternativePathToSampleSegmentation_2.toStdString() << std::endl;
//    }

//     message informing of download
//    QMessageBox msgBox;
//    msgBox.setText("Downloading sample data (100MB). This may take a while.");
//    msgBox.exec();

    QProgressDialog progressDialog("Downloading sample dataset, please wait...",
                                   QString(),
                                   0,
                                   0,
                                   this);
    progressDialog.setWindowModality(Qt::NonModal);
    progressDialog.setCancelButton(nullptr);
    progressDialog.setMinimumDuration(0);
    progressDialog.setWindowTitle("Downloading Sample Dataset");
    progressDialog.setAutoClose(false);
    progressDialog.setAutoReset(false);
    progressDialog.setRange(0, sampleDownloadCount * sampleDownloadProgressResolution);
    progressDialog.setValue(0);
    progressDialog.show();

    QCoreApplication::processEvents();

    QString downloadedFilePathMC, downloadedFilePathWGA, downloadedFilePathRefinement, downloadedFilePathBnd;
    std::tie(downloadedFilePathMC, downloadedFilePathWGA, downloadedFilePathRefinement, downloadedFilePathBnd) = downloadFiles(&progressDialog);

    progressDialog.close();

    const bool sampleDatasetAvailable = !downloadedFilePathMC.isEmpty() &&
                                        !downloadedFilePathWGA.isEmpty() &&
                                        !downloadedFilePathRefinement.isEmpty() &&
                                        !downloadedFilePathBnd.isEmpty() &&
                                        QFile::exists(downloadedFilePathMC) &&
                                        QFile::exists(downloadedFilePathWGA) &&
                                        QFile::exists(downloadedFilePathRefinement) &&
                                        QFile::exists(downloadedFilePathBnd);
    if (sampleDatasetAvailable) {
        graph->setBackgroundIdStrategy("backgroundIsLowestId");
        mySignalControl->addSegmentsGraphAsync(
            downloadedFilePathMC,
            [this, downloadedFilePathRefinement, downloadedFilePathWGA, downloadedFilePathBnd](
                SignalControl::LoadResult segmentsIndex) {
                if (!segmentsIndex) {
                    return;
                }
                mySignalControl->loadRefinementAsync(
                    downloadedFilePathRefinement,
                    "",
                    [this, downloadedFilePathWGA, downloadedFilePathBnd](SignalControl::LoadResult refinementIndex) {
                        if (!refinementIndex) {
                            return;
                        }
                        mySignalControl->addImageAsync(
                            downloadedFilePathWGA,
                            "",
                            [this, downloadedFilePathBnd](SignalControl::LoadResult imageIndex) {
                                if (!imageIndex) {
                                    return;
                                }
                                mySignalControl->loadMembraneProbabilityAsync(
                                    downloadedFilePathBnd,
                                    "",
                                    SignalControl::BoundaryLoadMode::BoundaryOnly,
                                    SignalControl::FloatBoundaryConversionMode::CastValues,
                                    [this, imageIndex](SignalControl::LoadResult boundaryIndex) {
                                        if (!boundaryIndex) {
                                            return;
                                        }
                                        QTreeWidgetItem *probabilityItem =
                                            mySignalControl->probabilityTreeWidget->topLevelItem(0);
                                        if (probabilityItem != nullptr) {
                                            mySignalControl->setIsActive(probabilityItem, false);
                                        }
                                        if (*imageIndex < mySignalControl->allSignalList.size()) {
                                            mySignalControl->setSignalNormAndRefresh(*imageIndex, 0, 175);
                                        }
                                    });
                            });
                    });
            });
    } else {
        SP_LOG_ERROR("io", QStringLiteral("Sample dataset download failed or produced incomplete files"));
        QMessageBox::critical(this,
                              tr("Sample download failed"),
                              tr("The sample dataset could not be downloaded. "
                                 "Please check the application log for details."));
    }
}

void MainWindow::showSegmentTable() {
    if (!segmentTableDialog) {
        segmentTableDialog = new SegmentTableDialog(graphBase, myOrthowindow, this);
        segmentTableDialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(mySignalControl, &SignalControl::selectedSegmentationNeighborMergeFinished,
                segmentTableDialog, &SegmentTableDialog::applyExternalNeighborMergeResult);
        connect(mySignalControl, &SignalControl::selectedSegmentationLabelsDeleted,
                segmentTableDialog, &SegmentTableDialog::applyExternalDeletedLabels);
        connect(segmentTableDialog, &SegmentTableDialog::neighborMergeRequested,
                mySignalControl, &SignalControl::mergeSelectedSegmentsWithNeighbors);
        segmentTableDialog->setDeleteSegmentationLabelsHandler(
            [this](dataType::SegmentsStorage::Pointer segmentation,
                   const std::unordered_set<dataType::SegmentIdType> &labels) {
                return mySignalControl->deleteSelectedSegmentationLabels(segmentation, labels);
            });
    }
    segmentTableDialog->show();
    segmentTableDialog->raise();
    segmentTableDialog->activateWindow();
}

void MainWindow::showNotesDialog() {
    if (!noteListDialog) {
        noteListDialog = new segment_puzzler::notes::NoteListDialog(noteStore, this);
        noteListDialog->setAttribute(Qt::WA_DeleteOnClose);
        noteListDialog->setMarkdownHeaderProvider([this]() { return buildNoteMarkdownHeader(); });
        noteListDialog->addAction(openHotkeysAction);
        noteListDialog->addAction(toggleShowNotePinsAction);
        noteListDialog->setShowNotesChecked(toggleShowNotePinsAction->isChecked());
        connect(toggleShowNotePinsAction, &QAction::toggled,
                noteListDialog, &segment_puzzler::notes::NoteListDialog::setShowNotesChecked);
        connect(noteListDialog, &segment_puzzler::notes::NoteListDialog::noteSelected,
                this, [this](const QString &noteId) {
                    if (selectedNoteId != noteId) {
                        selectedNoteId = noteId;
                        syncNotePinsToViewer();
                    }
                });
        connect(noteListDialog, &segment_puzzler::notes::NoteListDialog::noteActivated,
                this, &MainWindow::jumpToNote);
        connect(noteListDialog, &segment_puzzler::notes::NoteListDialog::showNotesToggled,
                toggleShowNotePinsAction, &QAction::setChecked);
        connect(noteListDialog, &segment_puzzler::notes::NoteListDialog::loadRequested,
                this, [this]() { loadNotes(); });
        connect(noteListDialog, &segment_puzzler::notes::NoteListDialog::saveRequested,
                this, [this]() { saveNotes(); });
        connect(noteListDialog, &segment_puzzler::notes::NoteListDialog::statusMessageRequested,
                this, &MainWindow::receiveStatusMessage);
        if (!selectedNoteId.isEmpty()) {
            noteListDialog->selectNoteById(selectedNoteId);
        }
    }
    noteListDialog->show();
    noteListDialog->raise();
    noteListDialog->activateWindow();
}

void MainWindow::handleNotePlacementRequested(int localX, int localY, int localZ) {
    using namespace segment_puzzler::notes;
    if (noteStore == nullptr || mySignalControl == nullptr || myOrthowindow == nullptr) {
        return;
    }
    if (taskRunner != nullptr && taskRunner->isBusy()) {
        return;
    }

    const VoxelCoord cropOffset = mySignalControl->referenceCropOffset();
    const VoxelCoord fullVoxel = localToFullVoxel({localX, localY, localZ}, cropOffset);
    const NoteLabels sampledLabels = mySignalControl->sampleNoteLabelsAtLocalVoxel(localX, localY, localZ);

    QString labelText = tr("Note at (%1, %2, %3):")
                            .arg(fullVoxel[0])
                            .arg(fullVoxel[1])
                            .arg(fullVoxel[2]);
    if (sampledLabels.segmentation.has_value()) {
        labelText += tr("  [label %1]").arg(*sampledLabels.segmentation);
    }

    const auto enteredText = promptForNoteText(
        this,
        tr("Add Note"),
        labelText,
        {},
        true);
    if (!enteredText.has_value()) {
        return;
    }

    const QString text = enteredText->trimmed();
    if (text.isEmpty()) {
        statusBar()->showMessage(tr("Empty note discarded."), 2500);
        return;
    }

    NoteEntry entry;
    entry.text = text;
    entry.voxel = fullVoxel;
    entry.referenceSource = mySignalControl->referenceSourcePath();
    entry.labelsAtVoxel = sampledLabels;
    entry.layers = mySignalControl->captureNoteLayers();

    const QString newId = noteStore->addNote(std::move(entry));
    if (noteListDialog) {
        noteListDialog->selectNoteById(newId);
    }
    // Keep the new pin highlighted even when the table filter hides its row.
    if (selectedNoteId != newId) {
        selectedNoteId = newId;
        syncNotePinsToViewer();
    }
    statusBar()->showMessage(
        tr("Added note %1 at (%2, %3, %4).")
            .arg(newId)
            .arg(fullVoxel[0])
            .arg(fullVoxel[1])
            .arg(fullVoxel[2]),
        4000);
}

void MainWindow::jumpToNote(const QString &noteId, bool restoreLayers) {
    using namespace segment_puzzler::notes;
    if (noteStore == nullptr || mySignalControl == nullptr || myOrthowindow == nullptr) {
        return;
    }
    if (taskRunner != nullptr && taskRunner->isBusy()) {
        statusBar()->showMessage(tr("Cannot jump to note while a task is running."), 3000);
        return;
    }

    const NoteEntry *note = noteStore->findById(noteId);
    if (note == nullptr) {
        return;
    }

    const VoxelCoord cropOffset = mySignalControl->referenceCropOffset();
    const auto localOpt = fullToLocalVoxel(note->voxel, cropOffset, currentLocalVolumeDims());
    if (!localOpt.has_value()) {
        statusBar()->showMessage(
            tr("Note %1 at (%2, %3, %4) is outside the currently loaded volume.")
                .arg(note->id)
                .arg(note->voxel[0])
                .arg(note->voxel[1])
                .arg(note->voxel[2]),
            5000);
        return;
    }

    SignalControl::NoteLayerRestoreResult restoreResult;
    if (restoreLayers && !note->layers.empty()) {
        restoreResult = mySignalControl->restoreNoteLayers(note->layers, noteStore->baseDirectory());
    }

    const VoxelCoord &local = *localOpt;
    if (!myOrthowindow->navigateToXYZ(
            static_cast<int>(local[0]),
            static_cast<int>(local[1]),
            static_cast<int>(local[2]),
            true)) {
        statusBar()->showMessage(
            tr("Could not navigate to note %1.").arg(note->id), 4000);
        return;
    }

    selectedNoteId = note->id;
    syncNotePinsToViewer();

    QStringList warnings;
    if (!restoreResult.missingLayers.isEmpty()) {
        warnings << tr("missing: %1").arg(restoreResult.missingLayers.join(QStringLiteral(", ")));
    }
    if (!restoreResult.ambiguousLayers.isEmpty()) {
        warnings << tr("ambiguous: %1").arg(restoreResult.ambiguousLayers.join(QStringLiteral(", ")));
    }
    if (!warnings.isEmpty()) {
        statusBar()->showMessage(
            tr("Jumped to note %1 (%2).").arg(note->id, warnings.join(QStringLiteral("; "))),
            6000);
    } else {
        statusBar()->showMessage(
            tr("Jumped to note %1 at (%2, %3, %4).")
                .arg(note->id)
                .arg(note->voxel[0])
                .arg(note->voxel[1])
                .arg(note->voxel[2]),
            3000);
    }
}

segment_puzzler::notes::VoxelCoord MainWindow::currentLocalVolumeDims() const {
    if (myOrthowindow == nullptr || myOrthowindow->xy == nullptr) {
        return {0, 0, 0};
    }
    return {
        static_cast<std::int64_t>(myOrthowindow->xy->getDimX()),
        static_cast<std::int64_t>(myOrthowindow->xy->getDimY()),
        static_cast<std::int64_t>(myOrthowindow->xy->getDimZ())
    };
}

segment_puzzler::notes::NoteMarkdownHeader MainWindow::buildNoteMarkdownHeader() const {
    segment_puzzler::notes::NoteMarkdownHeader header;
    if (noteStore != nullptr) {
        header.notesFilePath = noteStore->filePath();
    }
    if (mySignalControl != nullptr) {
        header.openLayers = mySignalControl->captureNoteLayers();
        header.cropOffset = mySignalControl->referenceCropOffset();
    }
    header.volumeDims = currentLocalVolumeDims();
    return header;
}

void MainWindow::syncNotePinsToViewer() {
    using namespace segment_puzzler::notes;
    if (myOrthowindow == nullptr || mySignalControl == nullptr || noteStore == nullptr) {
        return;
    }

    const VoxelCoord cropOffset = mySignalControl->referenceCropOffset();
    const VoxelCoord localDims = currentLocalVolumeDims();

    std::vector<NotePinOverlay> pins;
    std::optional<NotePinOverlay> selectedPin;
    pins.reserve(noteStore->notes().size());
    for (const auto &note : noteStore->notes()) {
        const auto localOpt = fullToLocalVoxel(note.voxel, cropOffset, localDims);
        if (!localOpt.has_value()) {
            continue;
        }
        NotePinOverlay pin;
        pin.id = note.id;
        pin.x = static_cast<int>((*localOpt)[0]);
        pin.y = static_cast<int>((*localOpt)[1]);
        pin.z = static_cast<int>((*localOpt)[2]);
        pin.text = note.text;
        pin.fullVoxelLabel = QStringLiteral("(%1, %2, %3)")
                                 .arg(note.voxel[0])
                                 .arg(note.voxel[1])
                                 .arg(note.voxel[2]);
        pin.selected = (note.id == selectedNoteId);
        if (pin.selected) {
            selectedPin = std::move(pin);
        } else {
            pins.push_back(std::move(pin));
        }
    }
    // Keep selected pin last so it renders on top and wins tooltip hit-testing.
    if (selectedPin.has_value()) {
        pins.push_back(std::move(*selectedPin));
    }
    myOrthowindow->setNotePins(pins);
}

bool MainWindow::confirmDiscardUnsavedNotes(const QString &actionDescription) {
    if (noteStore == nullptr || !noteStore->isDirty()) {
        return true;
    }
    QMessageBox confirmation(this);
    confirmation.setIcon(QMessageBox::Warning);
    confirmation.setWindowTitle(tr("Unsaved Notes"));
    confirmation.setText(tr("You have unsaved notes."));
    confirmation.setInformativeText(
        noteStore->hasUnsavedRecovery()
            ? tr("Save them before %1, or discard changes? Discarding them will also delete their recovery file.")
                  .arg(actionDescription)
            : tr("Save them before %1, or discard changes?").arg(actionDescription));
    auto *saveButton = confirmation.addButton(tr("Save..."), QMessageBox::AcceptRole);
    auto *discardButton = confirmation.addButton(tr("Discard"), QMessageBox::DestructiveRole);
    auto *cancelButton = confirmation.addButton(QMessageBox::Cancel);
    confirmation.setDefaultButton(saveButton);
    confirmation.setEscapeButton(cancelButton);
    confirmation.exec();
    if (confirmation.clickedButton() == saveButton) {
        return saveNotes();
    }
    return confirmation.clickedButton() == discardButton;
}

bool MainWindow::saveNotes() {
    if (noteStore == nullptr) {
        return false;
    }
    QSettings settings;
    QString initialPath = noteStore->filePath();
    if (initialPath.isEmpty()) {
        const QString sourceBasedPath = export_path_utils::suggestedExportPath(
            settings.value(QStringLiteral("default_save_dir")).toString(),
            {mySignalControl->referenceSourcePath(), graphBase->lastLoadedSourcePath},
            QString(),
            QStringLiteral("SegmentPuzzler"),
            QStringLiteral("_notes.json"));
        initialPath = export_path_utils::withSessionExportDirectory(
            sourceBasedPath, graphBase->lastExportPathThisSession);
    }

    QFileDialog dialog(this, tr("Save Notes"), initialPath,
                       tr("SegmentPuzzler Notes (*.json);;All Files (*)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(QStringLiteral("json"));
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty()) {
        return false;
    }
    const QString path = dialog.selectedFiles().front();

    QString error;
    if (!noteStore->saveToFile(path, &error)) {
        QMessageBox::critical(this, tr("Save Notes Failed"),
                              tr("Could not save notes to %1:\n%2").arg(path, error));
        return false;
    }
    settings.setValue(QStringLiteral("default_save_dir"), QFileInfo(path).absoluteFilePath());
    discardNotesQuitConfirmed = false;
    statusBar()->showMessage(
        tr("Saved %1 note(s) to %2.").arg(noteStore->count()).arg(QFileInfo(path).fileName()),
        4000);
    return true;
}

bool MainWindow::loadNotes() {
    if (noteStore == nullptr) {
        return false;
    }
    if (!confirmDiscardUnsavedNotes(tr("loading another notes file"))) {
        return false;
    }

    QSettings settings;
    QString initialDir;
    for (const QString &candidate : {noteStore->filePath(),
                                     mySignalControl->referenceSourcePath(),
                                     graphBase->lastLoadedSourcePath,
                                     settings.value(QStringLiteral("default_load_dir")).toString(),
                                     settings.value(QStringLiteral("default_save_dir")).toString()}) {
        initialDir = export_path_utils::directoryFromStoredPath(candidate);
        if (!initialDir.isEmpty()) {
            break;
        }
    }

    const QString path = QFileDialog::getOpenFileName(
        this,
        tr("Load Notes"),
        initialDir,
        tr("SegmentPuzzler Notes (*.json);;All Files (*)"));
    if (path.isEmpty()) {
        return false;
    }

    QString error;
    if (!noteStore->loadFromFile(path, &error)) {
        QMessageBox::critical(this, tr("Load Notes Failed"),
                              tr("Could not load notes from %1:\n%2").arg(path, error));
        return false;
    }
    discardNotesQuitConfirmed = false;
    selectedNoteId.clear();
    if (noteListDialog) {
        noteListDialog->selectNoteById(QString());
    }
    syncNotePinsToViewer();
    statusBar()->showMessage(
        tr("Loaded %1 note(s) from %2.").arg(noteStore->count()).arg(QFileInfo(path).fileName()),
        4000);
    return true;
}

void MainWindow::showLayerRenderOrder() {
    if (myOrthowindow == nullptr || myOrthowindow->isBusy()) {
        return;
    }

    const auto currentOrder = myOrthowindow->signalRenderOrder();
    const auto requestedOrder = requestLayerRenderOrder(this, currentOrder);
    if (!requestedOrder.has_value()) {
        return;
    }

    myOrthowindow->setSignalRenderOrder(*requestedOrder);
    SP_LOG_INFO("viewer.render",
                QStringLiteral("Updated render order for %1 layers")
                    .arg(requestedOrder->size()));
    statusBar()->showMessage(tr("Layer render order updated"), 3000);
}

void MainWindow::showVoxelSpacingSettings() {
    if (mySignalControl == nullptr || taskRunner == nullptr || taskRunner->isBusy()) {
        return;
    }
    const auto currentSpacing = mySignalControl->voxelSpacing();
    if (!currentSpacing.has_value()) {
        QMessageBox::information(
            this,
            tr("Voxel Spacing"),
            tr("Load an image or segmentation before setting voxel spacing."));
        return;
    }

    VoxelSpacingDialog dialog(*currentSpacing, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    const auto requestedSpacing = dialog.spacing();
    if (voxel_geometry::nearlyEqual(*currentSpacing, requestedSpacing)) {
        return;
    }
    mySignalControl->setVoxelSpacing(requestedSpacing);
    statusBar()->showMessage(
        tr("Voxel spacing updated to %1 x %2 x %3")
            .arg(requestedSpacing.x, 0, 'g', 8)
            .arg(requestedSpacing.y, 0, 'g', 8)
            .arg(requestedSpacing.z, 0, 'g', 8),
        4000);
}

void MainWindow::showLoggingSettings() {
    SP_LOG_INFO("app", QStringLiteral("Opening logging settings"));
    LoggingSettingsDialog dialog(this);
    dialog.exec();
}

void MainWindow::showRecoverySettings() {
    if (selectedSegmentationAutosave == nullptr
        || taskRunner == nullptr
        || taskRunner->isBusy()) {
        return;
    }

    const auto current = selectedSegmentationAutosave->currentSettings();
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Recovery"));

    auto *layout = new QVBoxLayout(&dialog);
    auto *enabledCheckBox = new QCheckBox(
        tr("Automatically save selected segmentation and notes"), &dialog);
    enabledCheckBox->setChecked(current.enabled);
    layout->addWidget(enabledCheckBox);

    auto *form = new QFormLayout();
    auto *intervalSpinBox = new QSpinBox(&dialog);
    intervalSpinBox->setRange(1, 120);
    intervalSpinBox->setValue(current.intervalMinutes);
    intervalSpinBox->setSuffix(tr(" min"));
    intervalSpinBox->setEnabled(current.enabled);
    form->addRow(tr("Segmentation save interval:"), intervalSpinBox);
    layout->addLayout(form);

    auto *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(enabledCheckBox, &QCheckBox::toggled, intervalSpinBox, &QSpinBox::setEnabled);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    SelectedSegmentationAutosave::Settings requested;
    requested.enabled = enabledCheckBox->isChecked();
    requested.intervalMinutes = intervalSpinBox->value();
    selectedSegmentationAutosave->applySettings(requested);
    if (noteStore != nullptr) {
        noteStore->setRecoveryEnabled(requested.enabled);
    }
}

void MainWindow::showCitation() {
    if (!citationDialog) {
        citationDialog = new CitationDialog(this);
    }
    citationDialog->show();
    citationDialog->raise();
    citationDialog->activateWindow();
}

void MainWindow::showHotkeys() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Keyboard Shortcuts"));
    dialog.resize(820, 620);
    dialog.setMinimumSize(640, 420);

    auto *layout = new QVBoxLayout(&dialog);
    auto *shortcutTree = new QTreeWidget(&dialog);
    shortcutTree->setColumnCount(2);
    shortcutTree->setHeaderLabels({tr("Shortcut"), tr("Action")});
    shortcutTree->setAlternatingRowColors(true);
    shortcutTree->setRootIsDecorated(true);
    shortcutTree->setUniformRowHeights(false);
    shortcutTree->setWordWrap(true);
    shortcutTree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    shortcutTree->header()->setSectionResizeMode(1, QHeaderView::Stretch);

    const auto addSection = [shortcutTree](const QString &title,
                                           std::initializer_list<std::pair<QString, QString>> entries) {
        auto *section = new QTreeWidgetItem(shortcutTree, {title});
        section->setFirstColumnSpanned(true);
        QFont sectionFont = section->font(0);
        sectionFont.setBold(true);
        section->setFont(0, sectionFont);
        for (const auto &[shortcut, description] : entries) {
            new QTreeWidgetItem(section, {shortcut, description});
        }
        section->setExpanded(true);
    };

    addSection(tr("Navigation & View"), {
        {tr("Command/Ctrl + Click"), tr("Center all orthogonal views on the clicked point.")},
        {tr("Middle Drag"), tr("Pan the current view.")},
        {tr("+ / −"), tr("Zoom all linked views in or out.")},
        {tr("Hold Space"), tr("Show only source images. Hide slice indicators and note pins.")},
        {tr("Hold A"), tr("Show annotations and overlays. Hide source images, slice indicators and note pins.")},
        {tr("↑ / ↓"), tr("Move one slice up or down in the stack.")},
        {tr("F9"), tr("Go to explicit X, Y, Z coordinates.")},
        {tr("F10"), tr("Go to a label ID in the selected segmentation.")}
    });
    addSection(tr("Notes"), {
        {tr("T + Left Click"), tr("Add a note at the clicked voxel with the current layers and LUTs.")},
        {tr("Enter / Shift + Enter"), tr("In the note editor, accept the text or insert a new line.")},
        {tr("F5"), tr("Show or hide note pins and labels in all slice views.")},
        {tr("F6"), tr("Open the Notes table. Select a single note to jump to its location.")},
        {tr("Command/Ctrl + Click"), tr("In the Notes table, add or remove a row from the selection.")},
        {tr("Shift + Click"), tr("Select a range of notes.")},
        {QKeySequence(QKeySequence::SelectAll).toString(QKeySequence::NativeText), tr("Select all visible rows in the Notes table.")},
        {QKeySequence(QKeySequence::Copy).toString(QKeySequence::NativeText), tr("Copy selected rows as Markdown. Copy All includes every visible row.")},
        {tr("Esc"), tr("In the Notes table, clear the selection. With no selection, close the window.")}
    });
    addSection(tr("Segmentation Editing"), {
        {tr("D + Click"), tr("Delete the segmentation label under the cursor.")},
        {tr("F + Click"), tr("Fill holes in the segmentation label under the cursor.")},
        {tr("G + Click"), tr("Apply a morphological opening to the clicked label.")},
        {tr("J + Click"), tr("Dilate the clicked label by one step.")},
        {tr("K + Click"), tr("Erode the clicked label by one step.")}
    });
    addSection(tr("Paint Mode"), {
        {tr("Q + Click"), tr("Use the clicked segmentation label as the paint label.")},
        {tr("0–9"), tr("Set the paint brush size from small to large.")},
        {tr("Left / Right Click"), tr("In paint mode, add to or erase from the current label.")}
    });
    addSection(tr("Supervoxels & Refinement"), {
        {tr("S + Click"), tr("Transfer the clicked working supervoxel to the selected segmentation.")},
        {tr("E + Click"), tr("Transfer the clicked supervoxel using Settings → Non-Overlapping Transfer.")},
        {tr("X + Click"), tr("Split the clicked working node into its initial nodes.")},
        {tr("C + Click"), tr("Cut the clicked initial label out of its working supervoxel.")},
        {tr("H + Click"), tr("Insert the clicked segmentation segment into the initial nodes.")},
        {tr("P + Click"), tr("Apply the selected refinement at the clicked position.")},
        {tr("R"), tr("Randomize categorical layer colors.")},
        {tr("F7"), tr("Run connected component split with the selected settings.")}
    });
    addSection(tr("3D & Analysis"), {
        {tr("M + Click"), tr("Open the clicked segment in the 3D surface view.")},
        {tr("N"), tr("Open all segments in a 3D surface view.")},
        {tr("W + Click"), tr("Open the clicked segment in the 3D split view with Projected Cut, Seeded Watershed, and Erosion Split.")},
        {tr("F8"), tr("Open the Segment Feature Table.")}
    });
    addSection(tr("Export & Diagnostics"), {
        {tr("U"), tr("Export a screenshot of the current orthogonal views.")}
    });

    layout->addWidget(shortcutTree, 1);

    auto *buttonBox = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttonBox, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttonBox);

    dialog.exec();
}


void MainWindow::receiveStatusMessage(const QString& string, int timeoutMs) {
    statusBar()->showMessage(string, timeoutMs);
}

void MainWindow::exportViewSeries(AnnotationSliceViewer *viewer) {
    if (viewer == nullptr) {
        return;
    }
    if (!viewer->hasSignals()) {
        QMessageBox::information(
            this,
            tr("View Series Export Unavailable"),
            tr("Load at least one layer before exporting a view series."));
        return;
    }

    const auto exportSpec = viewer->viewSeriesExportSpec();
    if (!exportSpec.has_value()) {
        SP_LOG_ERROR("io", QStringLiteral("Cannot export view series for invalid slice axis"));
        return;
    }

    const QDir exportDirectory(
        QDir::current().absoluteFilePath(SliceViewer::exportDirectoryName()));
    int existingFileCount = 0;
    for (int sliceIndex = 0; sliceIndex < exportSpec->sliceCount; ++sliceIndex) {
        if (exportDirectory.exists(exportSpec->fileName(sliceIndex))) {
            ++existingFileCount;
        }
    }

    if (existingFileCount > 0) {
        const auto reply = QMessageBox::question(
            this,
            tr("Overwrite View Series Files?"),
            tr("%1 of %2 PNG files for the %3 view already exist in:\n%4\n\n"
               "Do you want to overwrite them?")
                .arg(existingFileCount)
                .arg(exportSpec->sliceCount)
                .arg(exportSpec->planeName)
                .arg(exportDirectory.absolutePath()),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (reply != QMessageBox::Yes) {
            return;
        }
    }

    viewer->exportViewSeries();
}

void MainWindow::exportDebugInformation() {
    if (graphBase == nullptr || graphBase->pGraph == nullptr
        || graphBase->pEdgesInitialSegmentsImage == nullptr
        || graphBase->pWorkingSegmentsImage == nullptr) {
        QMessageBox::information(
            this,
            tr("Debug Export Unavailable"),
            tr("Load supervoxels before exporting debug information."));
        return;
    }

    const QString directory = QFileDialog::getExistingDirectory(
        this, tr("Choose Debug Export Folder"), QDir::homePath());
    if (directory.isEmpty()) return;

    const auto reply = QMessageBox::question(
        this,
        tr("Export Debug Information"),
        tr("Write six reports and two volumes to %1? The volumes can be large. "
           "Existing files with the same names will be overwritten.").arg(QDir::toNativeSeparators(directory)),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    if (reply != QMessageBox::Yes) {
        return;
    }

    if (taskRunner->isBusy()) return;
    taskRunner->runWithLabel(
        tr("Exporting debug information..."),
        [exportGraph = graph, directory] { exportGraph->exportDebugInformation(QDir(directory)); },
        [this, directory] { receiveStatusMessage(tr("Debug information exported to %1.").arg(directory)); });
}

void MainWindow::arm3DSegmentSplit() {
    update3DSegmentSplitActionState();
    if (splitSegment3DAction == nullptr || !splitSegment3DAction->isEnabled()) {
        return;
    }

    if (myOrthowindow != nullptr) {
        myOrthowindow->setAnnotationToolMode(SliceViewer::ToolMode::View3DSplit);
        myOrthowindow->flashShortcutLegendKey("3dsplit");
    }
    receiveStatusMessage(QStringLiteral(
        "Click a segment in the selected segmentation to open Projected Cut, Seeded Watershed, and Erosion Split in 3D."));
}

void MainWindow::update3DSegmentSplitActionState() {
    if (splitSegment3DAction == nullptr || mySignalControl == nullptr || taskRunner == nullptr) {
        return;
    }
    const bool selectedSegmentationAvailable =
        graphBase != nullptr && graphBase->pSelectedSegmentation != nullptr;
    splitSegment3DAction->setEnabled(
        mySignalControl->hasWorkingSegments() && selectedSegmentationAvailable && !taskRunner->isBusy());

    const QString description = tr(
        "Open a selected segment in the 3D split view and choose Projected Cut, Seeded Watershed, or Erosion Split.");
    splitSegment3DAction->setStatusTip(description);
    splitSegment3DAction->setToolTip(description);
}
