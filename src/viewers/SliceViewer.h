#ifndef HELLOWORLD_SLICEVIEWER_H
#define HELLOWORLD_SLICEVIEWER_H

#include <QLabel>
#include <QPixmap>
#include <itkImage.h>
#include <QSlider>
#include <src/viewers/SliceViewer.h>
#include "SliceViewerITKSignal.h"
#include "src/file_definitions/dataTypes.h"
#include "src/segment_handling/graphBase.h"
#include "src/segment_handling/Graph.h"
#include "src/viewers/VoxelSpacing.h"

#include <optional>

class TaskRunner;
class OrthoViewer;
class QPainter;

class SliceViewer : public QLabel {
Q_OBJECT

public:
    static const int Dimension = dataType::Dimension;
    using CharImageType = itk::Image<unsigned char, Dimension>;
    using ShortImageType = itk::Image<short, Dimension>;

    struct ViewSeriesExportSpec {
        QString planeName;
        QString filePrefix;
        int sliceCount = 0;

        QString fileName(int sliceIndex) const;
    };

//    ~SliceViewer() override;

    SliceViewer(std::shared_ptr<GraphBase> graphBaseIn, QWidget *parent = nullptr, bool verbose = false
    );
    SliceViewer(std::shared_ptr<GraphBase> graphBaseIn, TaskRunner *taskRunnerIn, QWidget *parent = nullptr, bool verbose = false
    );

    virtual void addSignal(SliceViewerITKSignal *signal);
    void removeSignal(itkSignalBase *signal);

    bool hasDimensionMisMatch(int dimXIn, int dimYIn, int dimZIn);

    void incrementSliceIndex();

    void decrementSliceIndex();

    void drawOtherViewerSliceIndicator(int otherSliceAxis, int otherSliceIndex);

    void updateMousePosition(int mouseX, int mouseY, int mouseZ);


    void setLinkedSlider(QSlider *linkedSliderIn);

    void setSliceIndexWithOutUpdating(int proposedSliceIndex);

    void addLinkedViewers(SliceViewer *viewer);

    void setLinkedViewers(std::vector<SliceViewer *> viewerList);
    void setOrthoViewer(OrthoViewer *orthoViewerIn);

    std::vector<SliceViewer *> getLinkedViewers();

    virtual void setSliceAxis(int proposedSliceAxis);

    int getCurrentSliceWidth() const;

    int getCurrentSliceHeight() const;

    int getSliceAxis();

    int getSliceIndex();

    bool isSliceIndexValid(int proposedSliceIndex);

    virtual void prepareSliceIndex(int proposedSliceIndex);


    void setAllViewersToXYZCoordinates(int posX, int posY);

    static unsigned int getSliceIndexFromXYZ(unsigned int targetSliceAxis, int x, int y, int z);

    unsigned long get3DIndexFromAnnotationSliceXY(int x, int y);

    unsigned long getAnnotationSliceXYFrom3D(itk::Index<3> index);



    // this can be as simple as update() or a custom repaint function
    virtual void updateFunction();

    // Freeze before a worker starts; unfreeze after its GUI commit.
    void setRenderingFrozen(bool frozen);

    void setImageOnlyMode(bool enabled);
    bool isImageOnlyMode() const { return imageOnlyMode; }
    void setOverlayOnlyMode(bool enabled);
    bool isOverlayOnlyMode() const { return overlayOnlyMode; }


    virtual void recalculateQImages();

    virtual void resetQImages();

    enum class ToolMode {
        None,
        Ctrl,        // Ctrl: center viewports on click, pan on drag
        Transfer,    // S: transfer working node to final segmentation
        NonOverlappingTransfer, // E: transfer working node if it meets the overlap limit
        Delete,      // D: delete label from final segmentation
        Split,       // X: split working node into initial nodes
        Cut,         // C: cut one initial segment out of a working node
        SelectColor, // Q: pick paint color from segmentation
        Refine,      // P: inject refinement segment (clears after click)
        Fill,        // F: morphological fill/close (clears after click)
        Open,        // G: morphological open/erode (clears after click)
        Dilate,      // J: single-step dilation on the clicked segmentation label
        Erode,       // K: single-step erosion on the clicked segmentation label
        Insert,      // H: insert segmentation segment into initial segments (clears after click)
        View3D,      // M: open a 3D view for the clicked segment (clears after click)
        View3DSplit, // W: open projected-cut, seeded-watershed, and erosion-split tools for a selected segment
        AddNote      // T: place a spatial note at the clicked voxel (clears after click)
    };
    ToolMode activeTool = ToolMode::None;

    std::shared_ptr<GraphBase> graphBase;
    TaskRunner *taskRunner;

    double zoomFactor;

    void modifyZoomInAllViewers(double factor);

    void modifyZoom(double factor);

    void setZoom(double zoom);

    virtual void setVoxelSpacing(const voxel_geometry::VoxelSpacing &spacing);
    voxel_geometry::VoxelSpacing getVoxelSpacing() const { return voxelSpacing; }
    voxel_geometry::PlaneScale getPlaneScale() const;
    QPoint slicePixelFromWidgetPoint(const QPoint &point) const;
    QRect slicePixelBoundsFromWidgetRect(const QRect &rect) const;
    QPointF widgetPositionForSlicePixel(double sliceX, double sliceY) const;
    QRect widgetRectForSlicePixelBounds(const QRect &rect) const;

    int predictedSliceIndex;
    std::mutex signalListMutex;
    std::vector<SliceViewerITKSignal *> signalList;

signals:

    void sendStatusMessage(QString, int timeoutMs = 0);
    void sendCoordinateStatusMessage(QString);
    void sliceIndexChanged(int sliceAxis, int sliceIndex);


public slots:

    void setSliceIndex(int proposedSliceIndex);

    void exportCurrentImageToFile(const QString &fileName);

    void exportView();
    void exportViewSeries();


protected:
    void paintEvent(QPaintEvent *event) override;

    void wheelEvent(QWheelEvent *event) override;

    void drawActiveSignalLayers(QPainter &painter, const QRect &targetRect);
    bool drawFrozenFrame();
    void clearSliceIndicatorCrossingGap();

    QImage backGroundImage;
    QImage sliceIndicatorImage;
    QPixmap frozenFrame;
    bool renderingFrozen = false;
    std::vector<SliceViewer *> linkedViewerList;

    bool verbose;
    bool imageOnlyMode;
    bool overlayOnlyMode;

    // sliceIndex and sliceAxis indicate current slice position
    // e.g. sliceAxis = 0 -> slice through xAxis, 1->yAxis, 2->zAxis
    // sliceIndex=50, sliceAxis=3 -> XY-View at z=50
    // sliceIndex=10, sliceAxis=0 -> YZ-View at z=10
    int sliceIndex, sliceAxis;

    // dimensions of the signals
    int dimX, dimY, dimZ;

    voxel_geometry::VoxelSpacing voxelSpacing;

    virtual void refreshBrushCursor();
    void syncViewerSizeToImage();

    void getXYZfromPixmapPos(int posX, int posY, int &xOut, int &yOut, int &zOut, bool adjustForZoom = true);

    int old_middle_click_translate_x_pos;
    int old_middle_click_translate_y_pos;
    OrthoViewer *orthoViewer() const;
public:
    int getDimX() const;

    int getDimY() const;

    int getDimZ() const;

    bool hasSignals() const;

    std::optional<ViewSeriesExportSpec> viewSeriesExportSpec() const;
    static QString exportDirectoryName();

protected:

    // coordinates of slice indicators
    int indexHorizontalIndicator;
    int indexVerticalIndicator;
    int lastMouseX, lastMouseY, lastMouseZ;

    // total number of signals
    int numberSignals;

    bool linkedSliderSet;
    QSlider *linkedSlider;

    // color of the qpainter pen
    QColor myPenColor;
    // color of the cursor. can be modified when in paintmode.
    QColor cursorColor;
    int myPenWidth;



private:
    void updateLastMouseXYZAfterSliceInOrDecrement();
    int sliceIndicatorSourcePenWidth(bool verticalLine) const;
    QRect sliceIndicatorRepaintRect(int otherSliceAxis, int otherSliceIndex) const;
    void scheduleSliceIndicatorRepaint(int otherSliceAxis, int newSliceIndex);
    OrthoViewer *linkedOrthoViewer;

};


#endif //HELLOWORLD_SLICEVIEWER_H
