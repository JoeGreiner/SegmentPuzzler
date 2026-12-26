#include "src/image_storage/StreamVByteImageStorage.h"
#include "src/image_storage/DenseImageStorage.h"
#include <QCoreApplication>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "src/segment_handling/Graph.h"
#include "src/segment_handling/SeededWatershedSplit.h"
#include "src/segment_handling/graphBase.h"
#include "src/utils/ConnectedComponentLabelSplitter.h"

namespace {

using SegmentIdType = dataType::SegmentIdType;
using ImagePointer = dataType::SegmentsImageType::Pointer;
using segment_puzzler::connected_components::ConnectedComponentSplitOptions;
using segment_puzzler::connected_components::ConnectivityStencil;
using segment_puzzler::connected_components::countConnectedComponentsByLabel;
using segment_puzzler::connected_components::countConnectedComponentsByLabelInRegions;
using segment_puzzler::connected_components::splitDisconnectedLabelComponentsInPlace;
using segment_puzzler::connected_components::visitLabelComponent;

int failTest(const std::string &message) {
    std::cerr << "Assertion failed: " << message << "\n";
    return 1;
}

ImagePointer makeImage(unsigned int dimX, unsigned int dimY, unsigned int dimZ) {
    auto image = dataType::SegmentsImageType::New();
    dataType::SegmentsImageType::IndexType start{};
    start.Fill(0);
    dataType::SegmentsImageType::SizeType size{{dimX, dimY, dimZ}};
    dataType::SegmentsImageType::RegionType region(start, size);
    image->SetRegions(region);
    image->Allocate();
    image->FillBuffer(0);
    return image;
}

std::size_t countLabel(const ImagePointer &image, SegmentIdType label) {
    const auto total = image->GetLargestPossibleRegion().GetNumberOfPixels();
    const SegmentIdType *buffer = image->GetBufferPointer();
    std::size_t count = 0;
    for (std::size_t index = 0; index < total; ++index) {
        count += buffer[index] == label ? 1U : 0U;
    }
    return count;
}

std::vector<SegmentIdType> copyImageBuffer(const ImagePointer &image) {
    const auto total = image->GetLargestPossibleRegion().GetNumberOfPixels();
    const SegmentIdType *buffer = image->GetBufferPointer();
    return {buffer, buffer + total};
}

struct GraphFixture {
    std::shared_ptr<GraphBase> graphBase;
    std::unique_ptr<Graph> graph;
};

GraphFixture buildGraphFixture(const ImagePointer &image) {
    GraphFixture fixture;
    fixture.graphBase = std::make_shared<GraphBase>();
    fixture.graphBase->pWorkingSegmentsImage = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(image);
    fixture.graph = std::make_unique<Graph>(fixture.graphBase, false);
    fixture.graphBase->pGraph = fixture.graph.get();
    fixture.graph->setPointerToIgnoredSegmentLabels(&fixture.graphBase->ignoredSegmentLabels);
    fixture.graph->constructFromVolume(image);
    return fixture;
}

int testUtilityConnectivityModes() {
    auto sixImage = makeImage(2, 2, 1);
    sixImage->SetPixel({0, 0, 0}, 1);
    sixImage->SetPixel({1, 1, 0}, 1);

    const std::unordered_set<SegmentIdType> labelsToCount{1};
    if (countConnectedComponentsByLabel(sixImage, labelsToCount, ConnectivityStencil::SixConnected).at(1) != 2 ||
        countConnectedComponentsByLabel(sixImage, labelsToCount, ConnectivityStencil::Full).at(1) != 1) {
        return failTest("Connected-component counting should use the requested connectivity stencil.");
    }
    const std::unordered_map<SegmentIdType, dataType::SegmentsImageType::RegionType> regionsByLabel{
        {1, sixImage->GetLargestPossibleRegion()}};
    if (countConnectedComponentsByLabelInRegions(
            sixImage, regionsByLabel, ConnectivityStencil::SixConnected).at(1) != 2 ||
        countConnectedComponentsByLabelInRegions(
            sixImage, regionsByLabel, ConnectivityStencil::Full).at(1) != 1) {
        return failTest("ROI connected-component counting should preserve connectivity semantics.");
    }

    auto offsetImage = dataType::SegmentsImageType::New();
    dataType::SegmentsImageType::IndexType offsetStart{{5, -2, 3}};
    dataType::SegmentsImageType::SizeType offsetSize{{2, 2, 1}};
    dataType::SegmentsImageType::RegionType offsetRegion(offsetStart, offsetSize);
    offsetImage->SetRegions(offsetRegion);
    offsetImage->Allocate();
    offsetImage->FillBuffer(0);
    offsetImage->SetPixel({5, -2, 3}, 7);
    offsetImage->SetPixel({6, -1, 3}, 7);
    const std::unordered_map<SegmentIdType, dataType::SegmentsImageType::RegionType> offsetRegions{
        {7, offsetRegion}};
    if (countConnectedComponentsByLabelInRegions(
            offsetImage, offsetRegions, ConnectivityStencil::SixConnected).at(7) != 2) {
        return failTest("ROI connectivity should support non-zero image indices.");
    }

    auto multiRegionImage = makeImage(4, 2, 1);
    multiRegionImage->SetPixel({0, 0, 0}, 1);
    multiRegionImage->SetPixel({0, 1, 0}, 1);
    multiRegionImage->SetPixel({2, 0, 0}, 2);
    multiRegionImage->SetPixel({3, 1, 0}, 2);
    const std::unordered_map<SegmentIdType, dataType::SegmentsImageType::RegionType> multiRegions{
        {1, multiRegionImage->GetLargestPossibleRegion()},
        {2, multiRegionImage->GetLargestPossibleRegion()}};
    const auto multiCounts = countConnectedComponentsByLabelInRegions(
        multiRegionImage, multiRegions, ConnectivityStencil::SixConnected);
    if (multiCounts.at(1) != 1 || multiCounts.at(2) != 2) {
        return failTest("ROI connectivity should count multiple labels independently.");
    }

    ConnectedComponentSplitOptions sixOptions;
    sixOptions.connectivity = ConnectivityStencil::SixConnected;
    sixOptions.ignoredLabels.insert(0);
    sixOptions.nextFreeLabel = 2;
    const auto sixStats = splitDisconnectedLabelComponentsInPlace(sixImage, sixOptions);
    if (sixStats.labelsSplit != 1 || sixStats.componentsCreated != 1) {
        return failTest("Diagonal voxels should split with 6-connected connectivity.");
    }
    if (countLabel(sixImage, 1) != 1 || countLabel(sixImage, 2) != 1) {
        return failTest("6-connected split should keep one original label and add one fresh label.");
    }

    auto fullImage = makeImage(2, 2, 1);
    fullImage->SetPixel({0, 0, 0}, 1);
    fullImage->SetPixel({1, 1, 0}, 1);

    ConnectedComponentSplitOptions fullOptions;
    fullOptions.connectivity = ConnectivityStencil::Full;
    fullOptions.ignoredLabels.insert(0);
    fullOptions.nextFreeLabel = 2;
    const auto fullStats = splitDisconnectedLabelComponentsInPlace(fullImage, fullOptions);
    if (fullStats.changed()) {
        return failTest("Diagonal voxels should stay connected with full connectivity.");
    }
    if (countLabel(fullImage, 1) != 2) {
        return failTest("Full connectivity should leave the original label unchanged.");
    }

    return 0;
}

int testSeededComponentTraversal() {
    auto image = makeImage(3, 3, 1);
    image->SetPixel({0, 0, 0}, 7);
    image->SetPixel({1, 0, 0}, 7);
    image->SetPixel({2, 1, 0}, 7); // Diagonal to the first component only.

    std::set<std::array<long, 3>> sixConnectedVoxels;
    const auto sixResult = visitLabelComponent(
        image,
        dataType::SegmentsImageType::IndexType{{0, 0, 0}},
        ConnectivityStencil::SixConnected,
        [&](const dataType::SegmentsImageType::IndexType &index) {
            sixConnectedVoxels.insert({index[0], index[1], index[2]});
            return true;
        });
    if (!sixResult.completed || sixResult.voxelCount != 2 ||
        sixConnectedVoxels != std::set<std::array<long, 3>>{{{0, 0, 0}}, {{1, 0, 0}}}) {
        return failTest("Seed traversal should visit only the selected 6-connected component.");
    }

    const auto fullResult = visitLabelComponent(
        image,
        dataType::SegmentsImageType::IndexType{{0, 0, 0}},
        ConnectivityStencil::Full,
        [](const dataType::SegmentsImageType::IndexType &) { return true; });
    if (!fullResult.completed || fullResult.voxelCount != 3) {
        return failTest("Full-connectivity seed traversal should include diagonal voxels.");
    }

    const auto stoppedResult = visitLabelComponent(
        image,
        dataType::SegmentsImageType::IndexType{{0, 0, 0}},
        ConnectivityStencil::SixConnected,
        [](const dataType::SegmentsImageType::IndexType &) { return false; });
    if (stoppedResult.completed || stoppedResult.voxelCount != 1) {
        return failTest("Seed traversal should report an early visitor stop.");
    }

    auto offsetImage = dataType::SegmentsImageType::New();
    dataType::SegmentsImageType::IndexType offsetStart{{5, -2, 3}};
    dataType::SegmentsImageType::SizeType offsetSize{{2, 1, 1}};
    dataType::SegmentsImageType::RegionType offsetRegion(offsetStart, offsetSize);
    offsetImage->SetRegions(offsetRegion);
    offsetImage->Allocate();
    offsetImage->FillBuffer(4);
    std::set<std::array<long, 3>> offsetVoxels;
    const auto offsetResult = visitLabelComponent(
        offsetImage,
        offsetStart,
        ConnectivityStencil::SixConnected,
        [&](const dataType::SegmentsImageType::IndexType &index) {
            offsetVoxels.insert({index[0], index[1], index[2]});
            return true;
        });
    if (!offsetResult.completed || offsetResult.voxelCount != 2 ||
        offsetVoxels.count({6, -2, 3}) != 1) {
        return failTest("Seed traversal should preserve non-zero ITK image indices.");
    }

    bool nullImageRejected = false;
    try {
        ImagePointer nullImage;
        static_cast<void>(visitLabelComponent(
            nullImage,
            dataType::SegmentsImageType::IndexType{{0, 0, 0}},
            ConnectivityStencil::SixConnected,
            [](const dataType::SegmentsImageType::IndexType &) { return true; }));
    } catch (const std::invalid_argument &) {
        nullImageRejected = true;
    }
    bool invalidSeedRejected = false;
    try {
        static_cast<void>(visitLabelComponent(
            image,
            dataType::SegmentsImageType::IndexType{{3, 0, 0}},
            ConnectivityStencil::SixConnected,
            [](const dataType::SegmentsImageType::IndexType &) { return true; }));
    } catch (const std::invalid_argument &) {
        invalidSeedRejected = true;
    }
    if (!nullImageRejected || !invalidSeedRejected) {
        return failTest("Seed traversal should reject null images and out-of-region seeds.");
    }

    bool oversizedGeometryRejected = false;
    try {
        dataType::SegmentsImageType::IndexType start{};
        dataType::SegmentsImageType::SizeType oversized{{
            std::numeric_limits<dataType::SegmentsImageType::SizeType::SizeValueType>::max(),
            2,
            1}};
        static_cast<void>(segment_puzzler::connected_components::detail::geometryForRegion(
            dataType::SegmentsImageType::RegionType(start, oversized)));
    } catch (const std::overflow_error &) {
        oversizedGeometryRejected = true;
    }
    if (!oversizedGeometryRejected) {
        return failTest("Component geometry should reject overflowing image dimensions.");
    }

    return 0;
}

int testFindPresentLabelsUsesCandidateSet() {
    auto image = makeImage(5, 1, 1);
    image->SetPixel({1, 0, 0}, 3);
    image->SetPixel({4, 0, 0}, 7);
    const auto present = utils::findPresentLabels(image, {2, 3, 7, 9});
    if (present != std::unordered_set<SegmentIdType>{3, 7}) {
        return failTest("Batched label presence should return only candidates found in the image.");
    }
    ImagePointer nullImage;
    if (!utils::findPresentLabels(nullImage, {}).empty()) {
        return failTest("An empty label candidate set should not require an image.");
    }
    bool nullImageRejected = false;
    try {
        static_cast<void>(utils::findPresentLabels(nullImage, {3}));
    } catch (const std::invalid_argument &) {
        nullImageRejected = true;
    }
    if (!nullImageRejected) {
        return failTest("Batched label presence should reject a null image for non-empty candidates.");
    }
    return 0;
}

int testUtilityLargestComponentKeepsOriginalLabel() {
    auto image = makeImage(4, 1, 1);
    image->SetPixel({0, 0, 0}, 1);
    image->SetPixel({1, 0, 0}, 1);
    image->SetPixel({3, 0, 0}, 1);

    ConnectedComponentSplitOptions options;
    options.connectivity = ConnectivityStencil::SixConnected;
    options.ignoredLabels.insert(0);
    options.nextFreeLabel = 5;
    const auto stats = splitDisconnectedLabelComponentsInPlace(image, options);
    if (stats.labelsSplit != 1 || stats.componentsCreated != 1) {
        return failTest("One disconnected label should create one fresh component.");
    }
    if (countLabel(image, 1) != 2 || countLabel(image, 5) != 1) {
        return failTest("Largest component should keep the original label.");
    }
    if (image->GetPixel({0, 0, 0}) != 1 || image->GetPixel({1, 0, 0}) != 1 ||
        image->GetPixel({3, 0, 0}) != 5) {
        return failTest("Unexpected relabeling for largest-component preservation.");
    }
    return 0;
}

int testUtilityIgnoresBackground() {
    auto image = makeImage(3, 1, 1);
    image->SetPixel({0, 0, 0}, 0);
    image->SetPixel({2, 0, 0}, 0);

    ConnectedComponentSplitOptions options;
    options.connectivity = ConnectivityStencil::SixConnected;
    options.ignoredLabels.insert(0);
    options.nextFreeLabel = 1;
    const auto stats = splitDisconnectedLabelComponentsInPlace(image, options);
    if (stats.changed() || countLabel(image, 0) != 3) {
        return failTest("Ignored background labels should not be split.");
    }
    return 0;
}

int testUtilityLimitsSplitToIncludedLabels() {
    auto image = makeImage(6, 2, 1);
    image->SetPixel({0, 0, 0}, 1);
    image->SetPixel({1, 0, 0}, 1);
    image->SetPixel({3, 0, 0}, 1);
    image->SetPixel({0, 1, 0}, 2);
    image->SetPixel({3, 1, 0}, 2);

    ConnectedComponentSplitOptions options;
    options.connectivity = ConnectivityStencil::SixConnected;
    options.includedLabels.insert(1);
    options.ignoredLabels.insert(0);
    options.nextFreeLabel = 3;
    const auto stats = splitDisconnectedLabelComponentsInPlace(image, options);

    if (stats.labelsVisited != 1 || stats.labelsSplit != 1
        || stats.componentsCreated != 1
        || stats.finalLabelsByOriginalLabel.at(1)
               != std::vector<SegmentIdType>{1, 3}) {
        return failTest("Targeted splitting should process only the included label.");
    }
    if (countLabel(image, 1) != 2 || countLabel(image, 3) != 1
        || countLabel(image, 2) != 2) {
        return failTest("Targeted splitting changed an unrelated disconnected label.");
    }
    return 0;
}

int testUtilityPreflightsLabelExhaustion() {
    const SegmentIdType maximumLabel = std::numeric_limits<SegmentIdType>::max();
    auto image = makeImage(7, 1, 1);
    image->SetPixel({0, 0, 0}, 1);
    image->SetPixel({2, 0, 0}, 1);
    image->SetPixel({4, 0, 0}, 1);
    image->SetPixel({6, 0, 0}, maximumLabel - 2);
    const auto before = copyImageBuffer(image);

    ConnectedComponentSplitOptions options;
    options.connectivity = ConnectivityStencil::SixConnected;
    options.includedLabels.insert(1);
    options.ignoredLabels.insert(0);
    options.nextFreeLabel = maximumLabel;
    bool threw = false;
    try {
        static_cast<void>(splitDisconnectedLabelComponentsInPlace(image, options));
    } catch (const std::overflow_error &) {
        threw = true;
    }
    if (!threw || copyImageBuffer(image) != before) {
        return failTest("Label exhaustion must not partially relabel the image.");
    }
    return 0;
}

int testGraphPreservesMergesAndSplitsWorkingOutput() {
    auto image = makeImage(5, 3, 1);
    image->SetPixel({1, 1, 0}, 1);
    image->SetPixel({4, 1, 0}, 1);
    image->SetPixel({2, 1, 0}, 2);

    auto fixture = buildGraphFixture(image);
    auto edgeIt = fixture.graph->initialLabelPairToTwoSidedInitialEdge.find({1, 2});
    if (edgeIt == fixture.graph->initialLabelPairToTwoSidedInitialEdge.end()) {
        return failTest("Expected an initial edge between labels 1 and 2.");
    }

    fixture.graph->mergeEdge(edgeIt->second.get());
    if (fixture.graph->workingNodes.size() != 1) {
        return failTest("Fixture merge should create one working node.");
    }

    const auto stats = fixture.graph->splitDisconnectedInitialSegments(ConnectivityStencil::SixConnected);
    if (stats.labelsSplit != 1 || stats.componentsCreated != 1) {
        return failTest("Disconnected initial label should split into one fresh initial node.");
    }
    if (fixture.graph->initialNodes.size() != 3) {
        return failTest("Graph should contain labels 1, 2, and the fresh split label.");
    }

    SegmentIdType freshInitialLabel = 0;
    for (const auto &initialEntry : fixture.graph->initialNodes) {
        if (initialEntry.first != 1 && initialEntry.first != 2) {
            freshInitialLabel = initialEntry.first;
        }
    }
    if (freshInitialLabel == 0) {
        return failTest("Fresh initial label was not found.");
    }

    if (fixture.graph->workingNodes.size() != 2) {
        return failTest("Disconnected preserved merge group should split into two working nodes.");
    }

    SegmentIdType mergedWorkingLabel = 0;
    SegmentIdType isolatedWorkingLabel = 0;
    for (const auto &workingEntry : fixture.graph->workingNodes) {
        const auto &subInitialNodes = workingEntry.second->subInitialNodes;
        if (subInitialNodes.count(1) > 0 && subInitialNodes.count(2) > 0) {
            mergedWorkingLabel = workingEntry.first;
        }
        if (subInitialNodes.size() == 1 && subInitialNodes.count(freshInitialLabel) > 0) {
            isolatedWorkingLabel = workingEntry.first;
        }
    }

    if (mergedWorkingLabel == 0 || isolatedWorkingLabel == 0 || mergedWorkingLabel == isolatedWorkingLabel) {
        return failTest("Working nodes should preserve the connected merge and isolate the split component.");
    }

    if (image->GetPixel({1, 1, 0}) != mergedWorkingLabel ||
        image->GetPixel({2, 1, 0}) != mergedWorkingLabel ||
        image->GetPixel({4, 1, 0}) != isolatedWorkingLabel) {
        return failTest("Working image labels do not match rebuilt working nodes.");
    }

    return 0;
}

int testDisconnectedRepairUsesWorkingConnectivity() {
    for (auto stencil : {ConnectivityStencil::SixConnected, ConnectivityStencil::Full}) {
        auto image = makeImage(7, 2, 1);
        image->SetPixel({1, 0, 0}, 2);
        image->SetPixel({2, 0, 0}, 3);
        image->SetPixel({4, 0, 0}, 1);
        image->SetPixel({5, 0, 0}, 2);
        image->SetPixel({0, 1, 0}, 2);
        auto fixture = buildGraphFixture(image);
        auto &graph = *fixture.graph;
        const auto &edges = graph.initialLabelPairToTwoSidedInitialEdge;
        const auto owner = *graph.mergeEdges({edges.at({1, 2})->numId, edges.at({2, 3})->numId}).begin();
        graph.splitDisconnectedInitialSegments(stencil);
        const auto left = image->GetPixel({1, 0, 0}), right = image->GetPixel({4, 0, 0});
        const auto diagonal = image->GetPixel({0, 1, 0});
        if (left == right || image->GetPixel({2, 0, 0}) != left || image->GetPixel({5, 0, 0}) != right)
            return failTest("Repair did not preserve face-connected constituents of a merge.");
        if (stencil == ConnectivityStencil::Full) {
            if (graph.workingNodes.size() != 2 || left != owner || diagonal != left)
                return failTest("The largest diagonal-connected group must retain its working label.");
        } else if (graph.workingNodes.size() != 3 || right != owner || diagonal == left || diagonal == right) {
            return failTest("A face-connected tie must retain the group with the smallest initial label.");
        }
    }
    return 0;
}

int testDetachMiddleInitialNode() {
    auto image = makeImage(5, 1, 1);
    for (int x = 1; x <= 3; ++x) image->SetPixel({x, 0, 0}, x);
    auto fixture = buildGraphFixture(image);
    auto &graph = *fixture.graph;
    const auto &edges = graph.initialLabelPairToTwoSidedInitialEdge;
    graph.mergeEdges({edges.at({1, 2})->numId, edges.at({2, 3})->numId});
    graph.removeInitialNodeFromWorkingNodeAtPosition(2, 0, 0);
    for (int x = 1; x <= 3; ++x) {
        const auto label = image->GetPixel({x, 0, 0});
        const auto &members = graph.workingNodes.at(label)->subInitialNodes;
        if (members.size() != 1 || !members.count(x)) return failTest("Detaching a bridge left disconnected members together.");
    }
    return 0;
}

int testInsertionBesideMergedNeighbor() {
    auto image = makeImage(5, 3, 1);
    for (int y = 0; y < 3; ++y)
        for (int x = 1; x <= 3; ++x) image->SetPixel({x, y, 0}, x);
    auto fixture = buildGraphFixture(image);
    auto &graph = *fixture.graph;
    const auto &edges = graph.initialLabelPairToTwoSidedInitialEdge;
    const auto internal = edges.at({2, 3})->numId;
    const auto merged = *graph.mergeEdges({internal}).begin();

    auto selected = makeImage(5, 3, 1);
    selected->SetPixel({1, 1, 0}, 9);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<SegmentIdType>::fromImage(selected);
    const auto result = graph.ensureSelectedSegmentationComponentInWorkingGraph(1, 1, 0);
    if (result.status != Graph::WorkingSegmentResolution::Status::Inserted ||
        !edges.count({2, result.workingLabel}) ||
        !graph.workingLabelPairToWorkingEdge.count({merged, result.workingLabel})) {
        return failTest("Insertion must connect to the touching initial node and its merged working node.");
    }
    for (int y = 0; y < 3; ++y)
        for (int x = 2; x <= 3; ++x)
            if (image->GetPixel({x, y, 0}) != merged) return failTest("Insertion split a neighboring merge.");
    return 0;
}

int testEnsureReusesExactSelectedComponent() {
    auto workingImage = makeImage(4, 3, 1);
    workingImage->SetPixel({1, 1, 0}, 1);
    workingImage->SetPixel({2, 1, 0}, 1);

    auto selectedImage = makeImage(4, 3, 1);
    selectedImage->SetPixel({1, 1, 0}, 9);
    selectedImage->SetPixel({2, 1, 0}, 9);
    selectedImage->SetPixel({3, 2, 0}, 9); // Diagonal only: not part of the clicked 6-component.

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    const auto imageBefore = copyImageBuffer(workingImage);
    const auto nextFreeIdBefore = fixture.graph->nextFreeId;
    const auto initialNodeCountBefore = fixture.graph->initialNodes.size();
    const auto workingNodeCountBefore = fixture.graph->workingNodes.size();

    const auto result = fixture.graph->ensureSelectedSegmentationComponentInWorkingGraph(1, 1, 0);
    if (result.status != Graph::WorkingSegmentResolution::Status::ReusedExisting || result.workingLabel != 1) {
        return failTest("An exact selected component should reuse the existing working node despite different labels.");
    }
    if (fixture.graph->nextFreeId != nextFreeIdBefore ||
        fixture.graph->initialNodes.size() != initialNodeCountBefore ||
        fixture.graph->workingNodes.size() != workingNodeCountBefore ||
        copyImageBuffer(workingImage) != imageBefore) {
        return failTest("The exact-component fast path must not mutate the graph or working image.");
    }
    return 0;
}

int expectSelectedGeometryInsertion(const std::vector<std::array<int, 3>> &workingVoxels,
                                    const std::vector<std::array<int, 3>> &selectedVoxels,
                                    const std::string &scenario,
                                    bool verifyRefinementRestore = false,
                                    const std::vector<std::array<int, 3>> &disconnectedSelectedVoxels = {}) {
    auto workingImage = makeImage(6, 4, 1);
    for (const auto &voxel : workingVoxels) {
        workingImage->SetPixel({voxel[0], voxel[1], voxel[2]}, 1);
    }

    auto selectedImage = makeImage(6, 4, 1);
    for (const auto &voxel : selectedVoxels) {
        selectedImage->SetPixel({voxel[0], voxel[1], voxel[2]}, 9);
    }
    for (const auto &voxel : disconnectedSelectedVoxels) {
        selectedImage->SetPixel({voxel[0], voxel[1], voxel[2]}, 9);
    }

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    const SegmentIdType expectedWorkingLabel = fixture.graph->nextFreeId;

    auto previousRefinement = makeImage(6, 4, 1);
    itkSignal<SegmentIdType> previousRefinementSignal(previousRefinement, false);
    if (verifyRefinementRestore) {
        fixture.graphBase->pSelectedRefinement = previousRefinementSignal.imageStorage;
        fixture.graphBase->pSelectedRefinementSignal = &previousRefinementSignal;
    }

    const auto &seed = selectedVoxels.front();
    const auto result = fixture.graph->ensureSelectedSegmentationComponentInWorkingGraph(
        seed[0], seed[1], seed[2]);
    if (result.status != Graph::WorkingSegmentResolution::Status::Inserted ||
        result.workingLabel != expectedWorkingLabel) {
        return failTest(scenario + ": differing geometry should insert one working segment.");
    }
    if (fixture.graph->nextFreeId != expectedWorkingLabel + 1 ||
        fixture.graph->workingNodes.count(expectedWorkingLabel) != 1) {
        return failTest(scenario + ": insertion should create exactly the expected fresh working label.");
    }
    for (const auto &voxel : selectedVoxels) {
        if (workingImage->GetPixel({voxel[0], voxel[1], voxel[2]}) != expectedWorkingLabel) {
            return failTest(scenario + ": inserted component is missing from the working image.");
        }
    }
    for (const auto &voxel : disconnectedSelectedVoxels) {
        if (workingImage->GetPixel({voxel[0], voxel[1], voxel[2]}) == expectedWorkingLabel) {
            return failTest(scenario + ": a disconnected occurrence of the selected label was inserted.");
        }
    }
    if (verifyRefinementRestore &&
        (fixture.graphBase->pSelectedRefinement != previousRefinementSignal.imageStorage ||
         fixture.graphBase->pSelectedRefinementSignal != &previousRefinementSignal)) {
        return failTest(scenario + ": temporary refinement pointers were not restored.");
    }
    return 0;
}

int testEnsureInsertsDifferentSelectedGeometry() {
    if (int result = expectSelectedGeometryInsertion(
            {{1, 1, 0}, {2, 1, 0}},
            {{1, 1, 0}, {1, 2, 0}},
            "equal-size shifted component",
            true,
            {{5, 3, 0}})) {
        return result;
    }
    if (int result = expectSelectedGeometryInsertion(
            {{1, 1, 0}, {2, 1, 0}, {3, 1, 0}},
            {{1, 1, 0}, {2, 1, 0}},
            "selected subset")) {
        return result;
    }
    if (int result = expectSelectedGeometryInsertion(
            {{1, 1, 0}, {2, 1, 0}},
            {{1, 1, 0}, {2, 1, 0}, {3, 1, 0}},
            "selected superset")) {
        return result;
    }
    if (int result = expectSelectedGeometryInsertion(
            {{5, 3, 0}},
            {{1, 1, 0}, {2, 1, 0}},
            "working-background click")) {
        return result;
    }
    if (int result = expectSelectedGeometryInsertion(
            {{1, 1, 0}, {5, 3, 0}},
            {{1, 1, 0}},
            "disconnected working node")) {
        return result;
    }
    return 0;
}

int testEnsureHandlesNoForegroundAndInconsistentWorkingNode() {
    auto workingImage = makeImage(3, 2, 1);
    workingImage->SetPixel({1, 1, 0}, 1);
    auto fixture = buildGraphFixture(workingImage);

    auto selectedBackground = makeImage(3, 2, 1);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedBackground);
    const auto nextFreeIdBefore = fixture.graph->nextFreeId;
    auto result = fixture.graph->ensureSelectedSegmentationComponentInWorkingGraph(1, 1, 0);
    if (result.status != Graph::WorkingSegmentResolution::Status::NoForeground ||
        fixture.graph->nextFreeId != nextFreeIdBefore) {
        return failTest("A selected-background click should not mutate the graph.");
    }

    auto mismatchedSelected = makeImage(4, 2, 1);
    mismatchedSelected->SetPixel({1, 1, 0}, 7);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(mismatchedSelected);
    result = fixture.graph->ensureSelectedSegmentationComponentInWorkingGraph(1, 1, 0);
    if (result.status != Graph::WorkingSegmentResolution::Status::Failed ||
        fixture.graph->nextFreeId != nextFreeIdBefore) {
        return failTest("Mismatched selected and working regions should fail without insertion.");
    }

    auto selectedForeground = makeImage(3, 2, 1);
    selectedForeground->SetPixel({1, 1, 0}, 7);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedForeground);
    fixture.graph->workingNodes.erase(1);
    result = fixture.graph->ensureSelectedSegmentationComponentInWorkingGraph(1, 1, 0);
    if (result.status != Graph::WorkingSegmentResolution::Status::Failed ||
        fixture.graph->nextFreeId != nextFreeIdBefore) {
        return failTest("A non-background working label without a WorkingNode should fail without insertion.");
    }
    return 0;
}

int testRefinementSynchronizesOverwrittenNodeMetadata() {
    {
        auto workingImage = makeImage(8, 1, 1);
        workingImage->SetPixel({1, 0, 0}, 1);
        workingImage->SetPixel({5, 0, 0}, 1);
        workingImage->SetPixel({2, 0, 0}, 2);
        workingImage->SetPixel({6, 0, 0}, 3);
        auto selectedImage = makeImage(8, 1, 1);
        selectedImage->SetPixel({1, 0, 0}, 9);

        auto fixture = buildGraphFixture(workingImage);
        fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
        const SegmentIdType insertedLabel = fixture.graph->nextFreeId;
        const auto inserted =
            fixture.graph->transferSegmentationSegmentToInitialSegment(1, 0, 0);
        const std::vector<Voxel> expectedSurvivingVoxels{Voxel(5, 0, 0)};
        if (inserted != insertedLabel || workingImage->GetPixel({5, 0, 0}) != 1 ||
            fixture.graph->initialNodes.count(1) != 1 ||
            fixture.graph->workingNodes.count(1) != 1 ||
            fixture.graph->initialNodes.at(1)->getVoxelArray() != expectedSurvivingVoxels ||
            fixture.graph->initialNodes.at(1)->roi.minX != 5 ||
            fixture.graph->initialNodes.at(1)->roi.maxX != 5 ||
            fixture.graph->workingNodes.at(1)->roi.minX != 5 ||
            fixture.graph->workingNodes.at(1)->roi.maxX != 5) {
            return failTest(
                "A surviving overwritten node must refresh its voxels and ROIs exactly.");
        }

        const Graph::EdgePairIdType replacedLocalEdge{1, 2};
        const Graph::EdgePairIdType survivingRemoteEdge{1, 3};
        const Graph::EdgePairIdType newLocalEdge{2, insertedLabel};
        const auto survivingOneSidedEdge =
            fixture.graph->initialNodes.at(1)->neighborLabelToOneSidedInitialEdge.find(3);
        const auto newOneSidedEdge =
            fixture.graph->initialNodes.at(insertedLabel)->neighborLabelToOneSidedInitialEdge.find(2);
        if (fixture.graph->initialLabelPairToTwoSidedInitialEdge.count(replacedLocalEdge) != 0 ||
            fixture.graph->initialLabelPairToTwoSidedInitialEdge.count(survivingRemoteEdge) != 1 ||
            fixture.graph->initialLabelPairToTwoSidedInitialEdge.count(newLocalEdge) != 1 ||
            fixture.graph->workingLabelPairToWorkingEdge.count(replacedLocalEdge) != 0 ||
            fixture.graph->workingLabelPairToWorkingEdge.count(survivingRemoteEdge) != 1 ||
            fixture.graph->workingLabelPairToWorkingEdge.count(newLocalEdge) != 1 ||
            fixture.graph->initialNodes.at(1)->neighborLabelToOneSidedInitialEdge.size() != 1 ||
            survivingOneSidedEdge ==
                fixture.graph->initialNodes.at(1)->neighborLabelToOneSidedInitialEdge.end() ||
            std::vector<Voxel>(survivingOneSidedEdge->second->voxels.begin(), survivingOneSidedEdge->second->voxels.end()) != std::vector<Voxel>{Voxel(5, 0, 0)} ||
            newOneSidedEdge ==
                fixture.graph->initialNodes.at(insertedLabel)->neighborLabelToOneSidedInitialEdge.end() ||
            std::vector<Voxel>(newOneSidedEdge->second->voxels.begin(), newOneSidedEdge->second->voxels.end()) != std::vector<Voxel>{Voxel(1, 0, 0)} ||
            fixture.graph->initialLabelPairToTwoSidedInitialEdge.at(survivingRemoteEdge)->getVoxelCount() != 2 ||
            fixture.graph->initialLabelPairToTwoSidedInitialEdge.at(newLocalEdge)->getVoxelCount() != 2) {
            return failTest(
                "Refinement must remove the replaced edge and preserve remote and new edges.");
        }
    }

    {
        auto workingImage = makeImage(4, 1, 1);
        workingImage->SetPixel({1, 0, 0}, 1);
        auto selectedImage = makeImage(4, 1, 1);
        selectedImage->SetPixel({1, 0, 0}, 9);

        auto fixture = buildGraphFixture(workingImage);
        fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
        const auto inserted =
            fixture.graph->transferSegmentationSegmentToInitialSegment(1, 0, 0);
        if (!inserted.has_value() || fixture.graph->initialNodes.count(1) != 0 ||
            fixture.graph->workingNodes.count(1) != 0 || countLabel(workingImage, 1) != 0) {
            return failTest("A fully replaced label should be removed after the authoritative scan.");
        }
    }
    {
        auto workingImage = makeImage(8, 1, 1);
        workingImage->SetPixel({1, 0, 0}, 1);
        workingImage->SetPixel({6, 0, 0}, 1);
        auto selectedImage = makeImage(8, 1, 1);
        selectedImage->SetPixel({1, 0, 0}, 9);
        auto fixture = buildGraphFixture(workingImage);
        fixture.graphBase->pSelectedSegmentation = segment_puzzler::StreamVByteImageStorage<SegmentIdType>::fromImage(*selectedImage);
        auto &voxels = fixture.graph->initialNodes.at(1)->voxels;
        voxels = {};
        voxels.emplace_back(1, 0, 0);
        const auto inserted = fixture.graph->transferSegmentationSegmentToInitialSegment(1, 0, 0);
        if (!inserted || fixture.graph->initialNodes.count(1) != 1 ||
            fixture.graph->initialNodes.at(1)->getVoxelArray() != std::vector<Voxel>{Voxel(6, 0, 0)}) {
            return failTest("An overwritten node must recover surviving voxels missing from its metadata.");
        }
    }
    return 0;
}

int testRefinementPrevalidationAndRoiStayMutationFree() {
    {
        auto workingImage = makeImage(4, 1, 1);
        workingImage->SetPixel({1, 0, 0}, 1);
        auto selectedImage = makeImage(4, 1, 1);
        selectedImage->SetPixel({1, 0, 0}, 9);
        auto fixture = buildGraphFixture(workingImage);
        fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
        fixture.graph->workingNodes.at(1).reset();
        const auto before = copyImageBuffer(workingImage);
        const auto nextFreeIdBefore = fixture.graph->nextFreeId;

        const auto inserted =
            fixture.graph->transferSegmentationSegmentToInitialSegment(1, 0, 0);
        if (inserted.has_value() || copyImageBuffer(workingImage) != before ||
            fixture.graph->nextFreeId != nextFreeIdBefore ||
            fixture.graph->initialNodes.count(nextFreeIdBefore) != 0) {
            return failTest("Missing WorkingNode prevalidation should abort before graph mutation.");
        }
    }

    {
        auto workingImage = makeImage(4, 1, 1);
        workingImage->SetPixel({1, 0, 0}, 1);
        auto refinementImage = makeImage(4, 1, 1);
        refinementImage->SetPixel({1, 0, 0}, 9);
        auto fixture = buildGraphFixture(workingImage);
        itkSignal<SegmentIdType> refinementSignal(refinementImage, false);
        refinementSignal.ROI_set = true;
        refinementSignal.ROI_fx = 2;
        refinementSignal.ROI_tx = 3;
        refinementSignal.ROI_fy = refinementSignal.ROI_ty = 0;
        refinementSignal.ROI_fz = refinementSignal.ROI_tz = 0;
        fixture.graphBase->pSelectedRefinement = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(refinementImage);
        fixture.graphBase->pSelectedRefinementSignal = &refinementSignal;
        const auto before = copyImageBuffer(workingImage);
        const auto nextFreeIdBefore = fixture.graph->nextFreeId;

        fixture.graph->refineWithSelectedRefinementAtPosition(1, 0, 0);
        if (copyImageBuffer(workingImage) != before ||
            fixture.graph->nextFreeId != nextFreeIdBefore) {
            return failTest("A seed outside the refinement ROI should not mutate the graph.");
        }
    }

    {
        auto workingImage = makeImage(4, 1, 1);
        workingImage->SetPixel({1, 0, 0}, 1);
        workingImage->SetPixel({2, 0, 0}, 1);
        auto refinementImage = makeImage(4, 1, 1);
        refinementImage->SetPixel({1, 0, 0}, 9);
        refinementImage->SetPixel({2, 0, 0}, 9);
        auto fixture = buildGraphFixture(workingImage);
        itkSignal<SegmentIdType> refinementSignal(refinementImage, false);
        refinementSignal.ROI_set = true;
        refinementSignal.ROI_fx = refinementSignal.ROI_tx = 1;
        refinementSignal.ROI_fy = refinementSignal.ROI_ty = 0;
        refinementSignal.ROI_fz = refinementSignal.ROI_tz = 0;
        fixture.graphBase->pSelectedRefinement = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(refinementImage);
        fixture.graphBase->pSelectedRefinementSignal = &refinementSignal;
        const SegmentIdType expectedLabel = fixture.graph->nextFreeId;

        fixture.graph->refineWithSelectedRefinementAtPosition(1, 0, 0);
        if (workingImage->GetPixel({1, 0, 0}) != expectedLabel ||
            workingImage->GetPixel({2, 0, 0}) != expectedLabel ||
            fixture.graphBase->pSelectedRefinement->imageInformation() != refinementImage.GetPointer() ||
            fixture.graphBase->pSelectedRefinementSignal != &refinementSignal) {
            return failTest("The ROI should gate only the seed and must not clip its connected component.");
        }
    }

    {
        auto workingImage = makeImage(4, 1, 1);
        workingImage->SetPixel({1, 0, 0}, 1);
        auto selectedImage = makeImage(4, 1, 1);
        selectedImage->SetPixel({1, 0, 0}, 9);
        auto fixture = buildGraphFixture(workingImage);
        fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
        fixture.graph->nextFreeId = std::numeric_limits<SegmentIdType>::max();
        const auto before = copyImageBuffer(workingImage);

        const auto inserted =
            fixture.graph->transferSegmentationSegmentToInitialSegment(1, 0, 0);
        if (inserted.has_value() || copyImageBuffer(workingImage) != before ||
            fixture.graph->initialNodes.count(std::numeric_limits<SegmentIdType>::max()) != 0) {
            return failTest("Label exhaustion should abort refinement before mutation.");
        }
    }
    return 0;
}

int testSelectedLabelSplitUsesGlobalIds() {
    auto reference = makeImage(20, 10, 4);
    reference->SetPixel({2, 2, 1}, 7);
    reference->SetPixel({3, 2, 1}, 7);
    reference->SetPixel({5, 2, 1}, 7);
    reference->SetPixel({19, 9, 3}, 1000);
    auto storage = segment_puzzler::StreamVByteImageStorage<SegmentIdType>::fromImage(*reference);
    ConnectedComponentSplitOptions options;
    options.includedLabels = {7};
    options.ignoredLabels = {0};
    const auto expected = splitDisconnectedLabelComponentsInPlace(reference, options);
    const auto actual = splitDisconnectedLabelComponentsInPlace(storage, options);
    const auto dense = storage->denseRegion(storage->GetLargestPossibleRegion());
    if (copyImageBuffer(dense) != copyImageBuffer(reference) ||
        actual.finalLabelsByOriginalLabel != expected.finalLabelsByOriginalLabel ||
        actual.maxLabel != expected.maxLabel || actual.nextFreeLabel != expected.nextFreeLabel)
        return failTest("Selected-label splitting must preserve global label allocation and voxel values.");
    const auto modified = storage->GetMTime();
    options.includedLabels = {42};
    const auto absent = splitDisconnectedLabelComponentsInPlace(storage, options);
    if (absent.labelsVisited || absent.voxelsRelabeled || storage->GetMTime() != modified ||
        absent.nextFreeLabel != actual.nextFreeLabel)
        return failTest("Splitting an absent label must leave the image unchanged.");
    return 0;
}

int testAutomaticSixConnected3DSplitPreparation() {
    auto workingImage = makeImage(5, 5, 5);
    auto selectedImage = makeImage(5, 5, 5);
    const std::vector<std::array<int, 3>> largestComponent{
        {1, 1, 0}, {1, 1, 1}, {1, 1, 2}};
    const std::vector<std::array<int, 3>> clickedComponent{
        {2, 2, 2}, {2, 2, 3}};
    for (const auto &voxel : largestComponent) {
        workingImage->SetPixel({voxel[0], voxel[1], voxel[2]}, 1);
        selectedImage->SetPixel({voxel[0], voxel[1], voxel[2]}, 10);
    }
    for (const auto &voxel : clickedComponent) {
        workingImage->SetPixel({voxel[0], voxel[1], voxel[2]}, 1);
        selectedImage->SetPixel({voxel[0], voxel[1], voxel[2]}, 10);
    }

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(10) + 1;

    ConnectedComponentSplitOptions options;
    options.connectivity = ConnectivityStencil::SixConnected;
    options.includedLabels.insert(10);
    options.ignoredLabels.insert(0);
    options.nextFreeLabel = 11;
    const auto stats = splitDisconnectedLabelComponentsInPlace(selectedImage, options);
    if (stats.finalLabelsByOriginalLabel.at(10)
            != std::vector<SegmentIdType>{10, 11}
        || countLabel(selectedImage, 10) != largestComponent.size()
        || countLabel(selectedImage, 11) != clickedComponent.size()
        || selectedImage->GetPixel({2, 2, 2}) != 11) {
        return failTest(
            "Automatic 3D preparation should keep the largest component label and relabel the clicked smaller component.");
    }
    selectedImage->Modified();

    auto resolution =
        fixture.graph->inspectSelectedSegmentationComponentInWorkingGraph(2, 2, 2);
    if (resolution.status != Graph::WorkingSegmentResolution::Status::NeedsInsertion) {
        return failTest(
            "A Full-connected but 6-disconnected WorkingNode should require targeted insertion.");
    }
    resolution = fixture.graph->ensureSelectedSegmentationComponentInWorkingGraph(2, 2, 2);
    if (resolution.status != Graph::WorkingSegmentResolution::Status::Inserted
        || workingImage->GetPixel({2, 2, 2}) != resolution.workingLabel
        || workingImage->GetPixel({1, 1, 2}) == resolution.workingLabel) {
        return failTest(
            "Automatic 3D preparation should isolate and insert only the clicked 6-connected component.");
    }
    const auto reused =
        fixture.graph->inspectSelectedSegmentationComponentInWorkingGraph(2, 2, 2);
    if (reused.status != Graph::WorkingSegmentResolution::Status::ReusedExisting
        || reused.workingLabel != resolution.workingLabel) {
        return failTest(
            "The inserted clicked component should immediately be reusable as an exact WorkingNode.");
    }

    const auto session =
        segment_puzzler::prepareSeededWatershedSplit(selectedImage, 11);
    if (session.connectedComponentCount != 1
        || session.voxelCount != clickedComponent.size()) {
        return failTest(
            "The 3D split session should contain only the clicked 6-connected component.");
    }
    std::array<segment_puzzler::SeededWatershedSplitSession::IndexType, 2> seeds;
    for (std::size_t seedIndex = 0; seedIndex < seeds.size(); ++seedIndex) {
        for (unsigned int axis = 0; axis < 3; ++axis) {
            seeds[seedIndex][axis] =
                clickedComponent[seedIndex][axis] - session.globalOffset[axis];
        }
    }
    const auto split =
        segment_puzzler::computeSeededWatershedSplit(session, seeds);
    if (!split.valid()
        || split.voxelCounts[0] + split.voxelCounts[1]
               != clickedComponent.size()) {
        return failTest(
            "The prepared watershed partition should cover only the clicked component.");
    }
    return 0;
}

int testRunwiseSegmentationDelete() {
    for (bool compressed : {false, true}) {
        auto image = dataType::SegmentsImageType::New();
        image->SetRegions({{-3, 5, 8}, {11, 5, 19}});
        image->Allocate();
        const std::array<SegmentIdType, 5> labels{0, 7, 11, 4000000000U, 900};
        const auto count = image->GetBufferedRegion().GetNumberOfPixels();
        for (std::size_t i = 0; i < count; ++i) image->GetBufferPointer()[i] = labels[(i / 3) % labels.size()];
        std::vector<SegmentIdType> expected(image->GetBufferPointer(), image->GetBufferPointer() + count);
        std::size_t deleted = 0;
        for (auto &value : expected) if (value == 0 || value == 7) { value = 900; ++deleted; }
        auto base = std::make_shared<GraphBase>();
        if (compressed) base->pSelectedSegmentation = segment_puzzler::StreamVByteImageStorage<SegmentIdType>::fromImage(*image);
        else base->pSelectedSegmentation = segment_puzzler::DenseImageStorage<SegmentIdType>::fromImage(image);
        base->selectedSegmentationContext = std::make_shared<volume_io::VolumeContext>();
        base->selectedSegmentationContext->background = 900;
        Graph graph(base, false);
        const auto before = base->pSelectedSegmentation->GetMTime();
        if (graph.deleteSegmentationLabels({0, 7, 900, 999999}) != deleted ||
            base->pSelectedSegmentation->GetMTime() <= before)
            return failTest("Runwise deletion count or modification time differs");
        const auto actual = base->pSelectedSegmentation->denseRegion(image->GetBufferedRegion());
        if (!std::equal(expected.begin(), expected.end(), actual->GetBufferPointer()))
            return failTest("Runwise deletion changed unrelated voxels");
        const auto unchanged = base->pSelectedSegmentation->GetMTime();
        if (graph.deleteSegmentationLabels({}) || graph.deleteSegmentationLabels({0, 7, 900, 999999}) ||
            base->pSelectedSegmentation->GetMTime() != unchanged)
            return failTest("Empty deletion changed the image");
    }
    return 0;
}

int testBulkSegmentationDeleteUsesOneGraphOperation() {
    auto selectedImage = makeImage(6, 1, 1);
    selectedImage->SetPixel({0, 0, 0}, 1);
    selectedImage->SetPixel({1, 0, 0}, 2);
    selectedImage->SetPixel({2, 0, 0}, 3);
    selectedImage->SetPixel({3, 0, 0}, 2);
    selectedImage->SetPixel({4, 0, 0}, 1);

    auto graphBase = std::make_shared<GraphBase>();
    graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    Graph graph(graphBase, false);

    const std::unordered_set<SegmentIdType> labelsToDelete{0, 1, 2};
    if (graph.deleteSegmentationLabels(labelsToDelete) != 4 ||
        countLabel(selectedImage, 1) != 0 || countLabel(selectedImage, 2) != 0 ||
        countLabel(selectedImage, 3) != 1 || countLabel(selectedImage, 0) != 5) {
        return failTest("Bulk segmentation delete should clear every requested foreground label once.");
    }

    graph.deleteSegmentationLabel(3);
    if (countLabel(selectedImage, 3) != 0 || countLabel(selectedImage, 0) != 6) {
        return failTest("Single-label segmentation delete should remain compatible with the bulk path.");
    }
    return 0;
}

int testSelectedSegmentationLabelsBelowVoxelCountUsesExclusiveThreshold() {
    auto workingImage = makeImage(7, 1, 1);
    workingImage->SetPixel({1, 0, 0}, 1);
    auto selectedImage = makeImage(7, 1, 1);
    selectedImage->SetPixel({0, 0, 0}, 10);
    selectedImage->SetPixel({1, 0, 0}, 20);
    selectedImage->SetPixel({2, 0, 0}, 20);
    selectedImage->SetPixel({3, 0, 0}, 30);
    selectedImage->SetPixel({4, 0, 0}, 30);
    selectedImage->SetPixel({5, 0, 0}, 30);

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->ignoredSegmentLabels.push_back(20);

    if (fixture.graph->selectedSegmentationLabelsBelowVoxelCount(3) !=
        std::vector<SegmentIdType>{10}) {
        return failTest(
            "Small-label scan should exclude ignored labels and labels exactly at the threshold.");
    }
    if (fixture.graph->selectedSegmentationLabelsBelowVoxelCount(4) !=
        std::vector<SegmentIdType>{10, 30}) {
        return failTest("Small-label scan should return sorted labels strictly below the threshold.");
    }
    return 0;
}

int testNeighborMergeChoosesSmallestExactNeighbor() {
    auto workingImage = makeImage(8, 1, 1);
    workingImage->SetPixel({1, 0, 0}, 1);
    workingImage->SetPixel({2, 0, 0}, 1);
    workingImage->SetPixel({3, 0, 0}, 2);
    workingImage->SetPixel({4, 0, 0}, 2);
    workingImage->SetPixel({5, 0, 0}, 2);
    workingImage->SetPixel({6, 0, 0}, 3);

    auto selectedImage = makeImage(8, 1, 1);
    selectedImage->SetPixel({1, 0, 0}, 10);
    selectedImage->SetPixel({2, 0, 0}, 10);
    selectedImage->SetPixel({3, 0, 0}, 20);
    selectedImage->SetPixel({4, 0, 0}, 20);
    selectedImage->SetPixel({5, 0, 0}, 20);
    selectedImage->SetPixel({6, 0, 0}, 30);

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(30) + 1;

    Graph::SegmentationNeighborMergeOptions options;
    options.neighborSelection = Graph::SegmentationNeighborSelection::Smallest;
    const auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors({20}, options);
    using Status = Graph::SegmentationNeighborMergeResult::Status;
    if (result.status != Status::Merged || result.requiredInsertionCount != 0 ||
        result.mergeableSelectedLabelCount != 1 || result.consumedLabelCount != 2 ||
        result.mergedGroupCount != 1 || !result.dataChanged ||
        result.newLabelByConsumedLabel != std::map<SegmentIdType, SegmentIdType>{{20, 31}, {30, 31}} ||
        result.voxelCountByConsumedLabel != std::map<SegmentIdType, std::size_t>{{20, 3}, {30, 1}} ||
        result.voxelCountByNewLabel != std::map<SegmentIdType, std::size_t>{{31, 4}}) {
        return failTest("Exact neighbor merge should merge the selected label with one result group.");
    }
    if (countLabel(selectedImage, 10) != 2 || countLabel(selectedImage, 20) != 0 ||
        countLabel(selectedImage, 30) != 0 || countLabel(selectedImage, 31) != 4) {
        return failTest("Neighbor merge did not choose the one-voxel neighbor over the two-voxel neighbor.");
    }
    const SegmentIdType mergedWorkingLabel = workingImage->GetPixel({3, 0, 0});
    if (mergedWorkingLabel == 0 || workingImage->GetPixel({6, 0, 0}) != mergedWorkingLabel) {
        return failTest("Exact neighbor merge did not merge the expected WorkingNodes.");
    }
    return 0;
}

int testNeighborMergeChoosesLargestExactNeighbor() {
    auto workingImage = makeImage(8, 1, 1);
    workingImage->SetPixel({1, 0, 0}, 1);
    workingImage->SetPixel({2, 0, 0}, 1);
    workingImage->SetPixel({3, 0, 0}, 2);
    workingImage->SetPixel({4, 0, 0}, 2);
    workingImage->SetPixel({5, 0, 0}, 2);
    workingImage->SetPixel({6, 0, 0}, 3);

    auto selectedImage = makeImage(8, 1, 1);
    selectedImage->SetPixel({1, 0, 0}, 10);
    selectedImage->SetPixel({2, 0, 0}, 10);
    selectedImage->SetPixel({3, 0, 0}, 20);
    selectedImage->SetPixel({4, 0, 0}, 20);
    selectedImage->SetPixel({5, 0, 0}, 20);
    selectedImage->SetPixel({6, 0, 0}, 30);

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(30) + 1;

    Graph::SegmentationNeighborMergeOptions options;
    options.neighborSelection = Graph::SegmentationNeighborSelection::Largest;
    const auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors({20}, options);
    using Status = Graph::SegmentationNeighborMergeResult::Status;
    if (result.status != Status::Merged || result.requiredInsertionCount != 0 ||
        result.mergeableSelectedLabelCount != 1 || result.consumedLabelCount != 2 ||
        result.mergedGroupCount != 1 || !result.dataChanged ||
        result.newLabelByConsumedLabel != std::map<SegmentIdType, SegmentIdType>{{10, 31}, {20, 31}} ||
        result.voxelCountByConsumedLabel != std::map<SegmentIdType, std::size_t>{{10, 2}, {20, 3}} ||
        result.voxelCountByNewLabel != std::map<SegmentIdType, std::size_t>{{31, 5}}) {
        return failTest("Largest-neighbor merge should choose the two-voxel neighbor.");
    }
    if (countLabel(selectedImage, 10) != 0 || countLabel(selectedImage, 20) != 0 ||
        countLabel(selectedImage, 30) != 1 || countLabel(selectedImage, 31) != 5) {
        return failTest("Largest-neighbor merge changed the wrong selected-segmentation labels.");
    }
    return 0;
}

int testNeighborMergeDefaultsToMostConnectedNeighbor() {
    auto workingImage = makeImage(7, 7, 1);
    auto selectedImage = makeImage(7, 7, 1);

    // Label 10 is the smallest neighbor and label 40 is the largest. Label 30
    // has a size between them, but shares the most faces with label 20.
    workingImage->SetPixel({2, 2, 0}, 1);
    selectedImage->SetPixel({2, 2, 0}, 10);
    for (int y = 2; y <= 4; ++y) {
        workingImage->SetPixel({3, y, 0}, 2);
        selectedImage->SetPixel({3, y, 0}, 20);
        workingImage->SetPixel({4, y, 0}, 3);
        selectedImage->SetPixel({4, y, 0}, 30);
    }
    workingImage->SetPixel({5, 3, 0}, 3);
    selectedImage->SetPixel({5, 3, 0}, 30);
    for (const std::array<int, 2> coordinate :
         {std::array<int, 2>{2, 4}, {1, 4}, {0, 4}, {0, 5}, {0, 6}, {1, 6}}) {
        workingImage->SetPixel({coordinate[0], coordinate[1], 0}, 4);
        selectedImage->SetPixel({coordinate[0], coordinate[1], 0}, 40);
    }

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(40) + 1;

    const Graph::SegmentationNeighborMergeOptions options;
    if (options.neighborSelection != Graph::SegmentationNeighborSelection::MostConnected) {
        return failTest("Most-connected neighbor selection should be the default.");
    }
    const auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors({20}, options);
    using Status = Graph::SegmentationNeighborMergeResult::Status;
    if (result.status != Status::Merged || result.mergeableSelectedLabelCount != 1 ||
        result.newLabelByConsumedLabel !=
            std::map<SegmentIdType, SegmentIdType>{{20, 41}, {30, 41}} ||
        result.voxelCountByNewLabel != std::map<SegmentIdType, std::size_t>{{41, 7}} ||
        countLabel(selectedImage, 10) != 1 || countLabel(selectedImage, 40) != 6 ||
        countLabel(selectedImage, 41) != 7) {
        return failTest(
            "Most-connected selection should differ from both size-based strategies.");
    }
    return 0;
}

int testMostConnectedMergeRefreshesSparseColorPresentation() {
    auto workingImage = makeImage(7, 7, 1);
    auto selectedImage = makeImage(7, 7, 1);

    workingImage->SetPixel({2, 2, 0}, 1);
    selectedImage->SetPixel({2, 2, 0}, 10);
    for (int y = 2; y <= 4; ++y) {
        workingImage->SetPixel({3, y, 0}, 2);
        selectedImage->SetPixel({3, y, 0}, 20);
        workingImage->SetPixel({4, y, 0}, 3);
        selectedImage->SetPixel({4, y, 0}, 30);
    }
    workingImage->SetPixel({5, 3, 0}, 3);
    selectedImage->SetPixel({5, 3, 0}, 30);

    auto fixture = buildGraphFixture(workingImage);
    itkSignal<SegmentIdType> workingSignal(workingImage, false);
    workingSignal.setCategoricalColorMode();
    workingSignal.setLabelRenderMode(itkSignalBase::LabelRenderMode::Boundaries);
    itkSignal<SegmentIdType> selectedSignal(selectedImage, false);
    selectedSignal.setCategoricalColorMode();
    selectedSignal.setLabelRenderMode(itkSignalBase::LabelRenderMode::Boundaries);
    fixture.graphBase->pWorkingSegments = &workingSignal;
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->pSelectedSegmentationSignal = &selectedSignal;
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(30) + 1;

    // Reproduce the reported presentation boundary without constructing
    // thousands of intermediate graph edits.
    fixture.graph->nextFreeId = 11971;
    const auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors(
        {20}, Graph::SegmentationNeighborMergeOptions{});
    if (result.status != Graph::SegmentationNeighborMergeResult::Status::Merged) {
        return failTest("Synthetic most-connected merge should complete.");
    }
    const SegmentIdType mergedWorkingLabel = workingImage->GetPixel({3, 3, 0});
    if (mergedWorkingLabel != 11971) {
        return failTest("Synthetic merge should create the reported first out-of-range Working label.");
    }

    if (!fixture.graphBase->rebuildEdgeColorPresentation()) {
        return failTest("GUI-side edge color presentation rebuild should succeed.");
    }

    const SegmentIdType mergedSelectedLabel = result.newLabelByConsumedLabel.at(20);
    const std::array<unsigned int, 3> sliceIndices{{3, 3, 0}};
    for (unsigned int axis = 0; axis < 3; ++axis) {
        std::vector<quint32> workingBuffer;
        const QImage workingSlice = workingSignal.calculateSliceQImage(
            sliceIndices[axis], axis, &workingBuffer);
        const QRgb workingColor = workingSignal.colorForLabel(mergedWorkingLabel);
        if (workingSlice.isNull() ||
            std::find(workingBuffer.begin(), workingBuffer.end(), workingColor) == workingBuffer.end()) {
            return failTest("Boundary rendering should show the new sparse Working label on every axis.");
        }

        std::vector<quint32> selectedBuffer;
        const QImage selectedSlice = selectedSignal.calculateSliceQImage(
            sliceIndices[axis], axis, &selectedBuffer);
        const QRgb selectedColor = selectedSignal.colorForLabel(mergedSelectedLabel);
        if (selectedSlice.isNull() ||
            std::find(selectedBuffer.begin(), selectedBuffer.end(), selectedColor) == selectedBuffer.end()) {
            return failTest("Boundary rendering should show the merged Selected label on every axis.");
        }
    }
    return 0;
}

int testMostConnectedNeighborUsesStableLabelTieBreak() {
    auto workingImage = makeImage(3, 3, 1);
    auto selectedImage = makeImage(3, 3, 1);
    workingImage->SetPixel({1, 1, 0}, 2);
    selectedImage->SetPixel({1, 1, 0}, 20);
    workingImage->SetPixel({0, 1, 0}, 3);
    selectedImage->SetPixel({0, 1, 0}, 30);
    workingImage->SetPixel({2, 1, 0}, 1);
    selectedImage->SetPixel({2, 1, 0}, 10);

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(30) + 1;

    const auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors(
        {20}, Graph::SegmentationNeighborMergeOptions{});
    using Status = Graph::SegmentationNeighborMergeResult::Status;
    if (result.status != Status::Merged ||
        result.newLabelByConsumedLabel !=
            std::map<SegmentIdType, SegmentIdType>{{10, 31}, {20, 31}} ||
        countLabel(selectedImage, 30) != 1 || countLabel(selectedImage, 31) != 2) {
        return failTest(
            "Most-connected ties should deterministically choose the smaller neighbor label.");
    }
    return 0;
}

int testNeighborMergeRejectsInvalidSelectionWithoutMutation() {
    auto workingImage = makeImage(2, 1, 1);
    auto selectedImage = makeImage(2, 1, 1);
    workingImage->SetPixel({0, 0, 0}, 1);
    workingImage->SetPixel({1, 0, 0}, 2);
    selectedImage->SetPixel({0, 0, 0}, 10);
    selectedImage->SetPixel({1, 0, 0}, 20);

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(20) + 1;
    const auto workingBefore = copyImageBuffer(workingImage);
    const auto selectedBefore = copyImageBuffer(selectedImage);
    const auto nextFreeIdBefore = fixture.graph->nextFreeId;
    const auto workingNodeCountBefore = fixture.graph->workingNodes.size();
    const auto initialNodeCountBefore = fixture.graph->initialNodes.size();

    Graph::SegmentationNeighborMergeOptions options;
    options.neighborSelection = static_cast<Graph::SegmentationNeighborSelection>(999);
    if (Graph::segmentationNeighborSelectionName(options.neighborSelection) != nullptr) {
        return failTest("An invalid neighbor-selection value should have no canonical name.");
    }
    const auto result =
        fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors({10}, options);
    using Status = Graph::SegmentationNeighborMergeResult::Status;
    if (result.status != Status::Failed || result.dataChanged ||
        copyImageBuffer(workingImage) != workingBefore ||
        copyImageBuffer(selectedImage) != selectedBefore ||
        fixture.graph->nextFreeId != nextFreeIdBefore ||
        fixture.graph->workingNodes.size() != workingNodeCountBefore ||
        fixture.graph->initialNodes.size() != initialNodeCountBefore) {
        return failTest(
            "An invalid neighbor-selection value should fail before mutating images or graph state.");
    }
    return 0;
}

int testNeighborMergeRequiresConfirmationBeforeInsertion() {
    auto workingImage = makeImage(6, 1, 1);
    workingImage->SetPixel({1, 0, 0}, 1);
    workingImage->SetPixel({2, 0, 0}, 1);
    workingImage->SetPixel({3, 0, 0}, 2);
    workingImage->SetPixel({4, 0, 0}, 2);

    auto selectedImage = makeImage(6, 1, 1);
    selectedImage->SetPixel({2, 0, 0}, 10);
    selectedImage->SetPixel({3, 0, 0}, 20);
    selectedImage->SetPixel({4, 0, 0}, 20);

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(20) + 1;
    const auto workingBefore = copyImageBuffer(workingImage);
    const auto selectedBefore = copyImageBuffer(selectedImage);
    const auto nextFreeIdBefore = fixture.graph->nextFreeId;
    const auto workingNodeCountBefore = fixture.graph->workingNodes.size();

    using Status = Graph::SegmentationNeighborMergeResult::Status;
    auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors(
        {10}, Graph::SegmentationNeighborMergeOptions{});
    if (result.status != Status::NeedsInsertionConfirmation || result.requiredInsertionCount != 1 ||
        result.dataChanged) {
        return failTest("A selected subset of a WorkingNode should require insertion confirmation.");
    }
    if (copyImageBuffer(workingImage) != workingBefore || copyImageBuffer(selectedImage) != selectedBefore ||
        fixture.graph->nextFreeId != nextFreeIdBefore ||
        fixture.graph->workingNodes.size() != workingNodeCountBefore) {
        return failTest("Insertion preflight must not mutate either segmentation or the WorkingGraph.");
    }

    Graph::SegmentationNeighborMergeOptions insertionOptions;
    insertionOptions.allowInsertion = true;
    result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors({10}, insertionOptions);
    if (result.status != Status::Merged || result.requiredInsertionCount != 1 ||
        result.mergedGroupCount != 1) {
        return failTest("Confirmed insertion should complete the neighbor merge.");
    }
    if (countLabel(selectedImage, 10) != 0 || countLabel(selectedImage, 20) != 0 ||
        countLabel(selectedImage, 21) != 3 || selectedImage->GetPixel({1, 0, 0}) != 0) {
        return failTest("Confirmed insertion merge produced unexpected selected-segmentation voxels.");
    }
    return 0;
}

int testNeighborMergeRepairsWorkingNodeSplitByInsertion() {
    auto workingImage = makeImage(8, 5, 3);
    workingImage->SetPixel({2, 2, 1}, 1);
    workingImage->SetPixel({3, 2, 1}, 2);
    workingImage->SetPixel({4, 2, 1}, 3);
    workingImage->SetPixel({5, 2, 1}, 3);

    auto fixture = buildGraphFixture(workingImage);
    const auto edge = fixture.graph->initialLabelPairToTwoSidedInitialEdge.find({1, 2});
    if (edge == fixture.graph->initialLabelPairToTwoSidedInitialEdge.end()) {
        return failTest("Expected an initial edge for the exact merged WorkingNode fixture.");
    }
    fixture.graph->mergeEdge(edge->second.get());

    auto selectedImage = makeImage(8, 5, 3);
    selectedImage->SetPixel({2, 2, 1}, 10);
    selectedImage->SetPixel({3, 2, 1}, 10);
    selectedImage->SetPixel({4, 2, 1}, 20);
    selectedImage->SetPixel({5, 2, 1}, 30);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(30) + 1;

    Graph::SegmentationNeighborMergeOptions options;
    options.allowInsertion = true;
    const auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors({10}, options);
    using Status = Graph::SegmentationNeighborMergeResult::Status;
    if (result.status != Status::Merged || result.requiredInsertionCount != 1 ||
        result.mergedGroupCount != 1 || countLabel(selectedImage, 31) != 3 ||
        countLabel(selectedImage, 10) != 0 || countLabel(selectedImage, 20) != 0 ||
        countLabel(selectedImage, 30) != 1) {
        return failTest(
            "Neighbor merge should restore an exact WorkingNode split by a nearby insertion.");
    }

    const SegmentIdType mergedWorkingLabel = workingImage->GetPixel({2, 2, 1});
    if (mergedWorkingLabel == 0 || workingImage->GetPixel({3, 2, 1}) != mergedWorkingLabel ||
        workingImage->GetPixel({4, 2, 1}) != mergedWorkingLabel ||
        workingImage->GetPixel({5, 2, 1}) == mergedWorkingLabel) {
        return failTest("Repaired neighbor merge produced unexpected Working Segments.");
    }
    return 0;
}

int testNeighborMergeCountPreflightRejectsDifferentVoxelSet() {
    auto workingImage = makeImage(6, 1, 1);
    workingImage->SetPixel({1, 0, 0}, 1);
    workingImage->SetPixel({2, 0, 0}, 1);
    workingImage->SetPixel({3, 0, 0}, 2);
    workingImage->SetPixel({4, 0, 0}, 2);

    auto selectedImage = makeImage(6, 1, 1);
    selectedImage->SetPixel({2, 0, 0}, 10);
    selectedImage->SetPixel({3, 0, 0}, 10);
    selectedImage->SetPixel({4, 0, 0}, 20);

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(20) + 1;
    const auto workingBefore = copyImageBuffer(workingImage);
    const auto selectedBefore = copyImageBuffer(selectedImage);

    const auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors(
        {10}, Graph::SegmentationNeighborMergeOptions{});
    using Status = Graph::SegmentationNeighborMergeResult::Status;
    if (result.status != Status::NeedsInsertionConfirmation ||
        result.requiredInsertionCount != 2 || result.dataChanged ||
        copyImageBuffer(workingImage) != workingBefore ||
        copyImageBuffer(selectedImage) != selectedBefore) {
        return failTest(
            "Count-based merge preflight must reject an equal-sized WorkingNode with different voxels.");
    }
    return 0;
}

int testNeighborMergeCombinesSelectedChainsOnce() {
    auto workingImage = makeImage(8, 1, 1);
    auto selectedImage = makeImage(8, 1, 1);
    for (int x = 1; x <= 3; ++x) {
        workingImage->SetPixel({x, 0, 0}, 1);
        selectedImage->SetPixel({x, 0, 0}, 10);
    }
    for (int x = 4; x <= 5; ++x) {
        workingImage->SetPixel({x, 0, 0}, 2);
        selectedImage->SetPixel({x, 0, 0}, 20);
    }
    workingImage->SetPixel({6, 0, 0}, 3);
    selectedImage->SetPixel({6, 0, 0}, 30);

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(30) + 1;

    Graph::SegmentationNeighborMergeOptions options;
    options.neighborSelection = Graph::SegmentationNeighborSelection::Smallest;
    const auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors({10, 20}, options);
    using Status = Graph::SegmentationNeighborMergeResult::Status;
    if (result.status != Status::Merged || result.mergeableSelectedLabelCount != 2 ||
        result.consumedLabelCount != 3 || result.mergedGroupCount != 1 ||
        result.voxelCountByNewLabel != std::map<SegmentIdType, std::size_t>{{31, 6}}) {
        return failTest("A selected merge chain should produce one deduplicated result group.");
    }
    if (countLabel(selectedImage, 10) != 0 || countLabel(selectedImage, 20) != 0 ||
        countLabel(selectedImage, 30) != 0 || countLabel(selectedImage, 31) != 6) {
        return failTest("Selected merge chain was not transferred as one fresh segmentation label.");
    }
    return 0;
}

int testNeighborMergeDeduplicatesMutualSelection() {
    auto workingImage = makeImage(6, 1, 1);
    auto selectedImage = makeImage(6, 1, 1);
    for (int x = 1; x <= 2; ++x) {
        workingImage->SetPixel({x, 0, 0}, 1);
        selectedImage->SetPixel({x, 0, 0}, 10);
    }
    for (int x = 3; x <= 4; ++x) {
        workingImage->SetPixel({x, 0, 0}, 2);
        selectedImage->SetPixel({x, 0, 0}, 20);
    }

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(20) + 1;

    const auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors(
        {10, 20}, Graph::SegmentationNeighborMergeOptions{});
    using Status = Graph::SegmentationNeighborMergeResult::Status;
    if (result.status != Status::Merged || result.mergeableSelectedLabelCount != 2 ||
        result.consumedLabelCount != 2 || result.mergedGroupCount != 1 ||
        result.voxelCountByNewLabel != std::map<SegmentIdType, std::size_t>{{21, 4}} ||
        countLabel(selectedImage, 21) != 4) {
        return failTest("Mutually selected neighbors should merge once without swapping labels.");
    }
    return 0;
}

int testNeighborMergePropagatesOnlyNewSmallLabels() {
    auto workingImage = makeImage(10, 1, 1);
    auto selectedImage = makeImage(10, 1, 1);
    const std::array<SegmentIdType, 8> workingLabels{{1, 2, 2, 3, 3, 4, 0, 5}};
    const std::array<SegmentIdType, 8> selectedLabels{{10, 20, 20, 30, 30, 40, 0, 50}};
    for (std::size_t offset = 0; offset < workingLabels.size(); ++offset) {
        const int x = static_cast<int>(offset + 1);
        workingImage->SetPixel({x, 0, 0}, workingLabels[offset]);
        selectedImage->SetPixel({x, 0, 0}, selectedLabels[offset]);
    }

    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(50) + 1;

    constexpr std::size_t threshold = 6;
    auto candidates = fixture.graph->selectedSegmentationLabelsBelowVoxelCount(threshold);
    std::size_t deferredNoNeighborCount = 0;
    std::size_t iterationCount = 0;
    while (!candidates.empty()) {
        Graph::SegmentationNeighborMergeOptions options;
        options.neighborSelection = Graph::SegmentationNeighborSelection::Smallest;
        const auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors(
            candidates,
            options);
        using Status = Graph::SegmentationNeighborMergeResult::Status;
        if (result.status != Status::Merged) {
            return failTest("Incremental neighbor-merge fixture should merge every scheduled round.");
        }
        deferredNoNeighborCount += result.skippedNoNeighborCount;
        candidates.clear();
        for (const auto &[label, voxelCount] : result.voxelCountByNewLabel) {
            if (voxelCount < threshold) {
                candidates.push_back(label);
            }
        }
        ++iterationCount;
    }

    if (iterationCount != 2 || deferredNoNeighborCount != 1 ||
        countLabel(selectedImage, 50) != 1 || countLabel(selectedImage, 53) != 6 ||
        fixture.graph->selectedSegmentationLabelsBelowVoxelCount(threshold) !=
            std::vector<SegmentIdType>{50}) {
        return failTest(
            "Only new below-threshold merge results should be propagated; isolated labels stay deferred.");
    }
    return 0;
}

int testNeighborMergeSkipsIsolatedAndRecoversDisconnectedLabels() {
    using Status = Graph::SegmentationNeighborMergeResult::Status;
    {
        auto workingImage = makeImage(5, 1, 1);
        workingImage->SetPixel({1, 0, 0}, 1);
        workingImage->SetPixel({3, 0, 0}, 2);
        auto selectedImage = makeImage(5, 1, 1);
        selectedImage->SetPixel({1, 0, 0}, 10);
        selectedImage->SetPixel({3, 0, 0}, 20);
        auto fixture = buildGraphFixture(workingImage);
        fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
        fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(20) + 1;
        const auto selectedBefore = copyImageBuffer(selectedImage);

        const auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors(
            {10}, Graph::SegmentationNeighborMergeOptions{});
        if (result.status != Status::NothingToMerge || result.skippedNoNeighborCount != 1 ||
            copyImageBuffer(selectedImage) != selectedBefore) {
            return failTest("An isolated selected label should be skipped without mutation.");
        }
    }
    {
        auto workingImage = makeImage(4, 1, 1);
        workingImage->SetPixel({0, 0, 0}, 1);
        workingImage->SetPixel({1, 0, 0}, 2);
        workingImage->SetPixel({2, 0, 0}, 1);
        auto selectedImage = makeImage(4, 1, 1);
        selectedImage->SetPixel({0, 0, 0}, 10);
        selectedImage->SetPixel({1, 0, 0}, 20);
        selectedImage->SetPixel({2, 0, 0}, 10);
        auto fixture = buildGraphFixture(workingImage);
        fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
        fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(20) + 1;
        const auto workingBefore = copyImageBuffer(workingImage);
        const auto selectedBefore = copyImageBuffer(selectedImage);

        auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors(
            {10}, Graph::SegmentationNeighborMergeOptions{});
        if (result.status != Status::NeedsConnectedComponentConfirmation ||
            result.disconnectedLabelCount != 1 || result.disconnectedRegionCount != 2 ||
            copyImageBuffer(workingImage) != workingBefore || copyImageBuffer(selectedImage) != selectedBefore ||
            fixture.graph->nextFreeId != 3 || fixture.graph->workingNodes.size() != 2) {
            return failTest("A disconnected involved label should request confirmation without mutation.");
        }

        Graph::SegmentationNeighborMergeOptions connectedComponentOptions;
        connectedComponentOptions.allowInsertion = true;
        connectedComponentOptions.allowConnectedComponentSplit = true;
        result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors(
            {10}, connectedComponentOptions);
        if (result.status != Status::Merged || !result.dataChanged ||
            result.disconnectedLabelCount != 1 || result.disconnectedRegionCount != 2 ||
            result.mergedGroupCount != 1 ||
            result.voxelCountByNewLabel != std::map<SegmentIdType, std::size_t>{{22, 3}} ||
            countLabel(selectedImage, 22) != 3 ||
            countLabel(selectedImage, 10) != 0 || countLabel(selectedImage, 20) != 0 ||
            countLabel(selectedImage, 21) != 0) {
            return failTest("Confirmed Connected Components should reinsert and merge every connected region.");
        }
    }
    {
        auto workingImage = makeImage(5, 1, 1);
        workingImage->SetPixel({0, 0, 0}, 1);
        workingImage->SetPixel({1, 0, 0}, 2);
        workingImage->SetPixel({3, 0, 0}, 2);
        auto selectedImage = makeImage(5, 1, 1);
        selectedImage->SetPixel({0, 0, 0}, 10);
        selectedImage->SetPixel({1, 0, 0}, 20);
        selectedImage->SetPixel({3, 0, 0}, 20);
        auto fixture = buildGraphFixture(workingImage);
        fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
        fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(20) + 1;

        auto result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors(
            {10}, Graph::SegmentationNeighborMergeOptions{});
        if (result.status != Status::NeedsConnectedComponentConfirmation ||
            result.disconnectedLabelCount != 1 || result.disconnectedRegionCount != 2) {
            return failTest("A disconnected chosen neighbor should also request confirmation.");
        }

        Graph::SegmentationNeighborMergeOptions connectedComponentOptions;
        connectedComponentOptions.allowInsertion = true;
        connectedComponentOptions.allowConnectedComponentSplit = true;
        result = fixture.graph->mergeSelectedSegmentationLabelsWithNeighbors(
            {10}, connectedComponentOptions);
        if (result.status != Status::Merged || result.disconnectedLabelCount != 1 ||
            result.disconnectedRegionCount != 2 ||
            result.voxelCountByNewLabel != std::map<SegmentIdType, std::size_t>{{22, 2}} ||
            fixture.graph->selectedSegmentationLabelsBelowVoxelCount(2) !=
                std::vector<SegmentIdType>{21} ||
            countLabel(selectedImage, 21) != 1 ||
            countLabel(selectedImage, 22) != 2 || countLabel(selectedImage, 10) != 0 ||
            countLabel(selectedImage, 20) != 0) {
            return failTest("A disconnected chosen neighbor should split before its adjacent region is merged.");
        }
    }
    return 0;
}

int testLabelOverlapReportsLargestAndSecondNonZeroOverlap() {
    auto refinementImage = makeImage(10, 1, 1);
    for (int x = 2; x < 7; ++x) {
        refinementImage->SetPixel({x, 0, 0}, 10);
    }
    for (int x = 7; x < 10; ++x) {
        refinementImage->SetPixel({x, 0, 0}, 20);
    }

    std::vector<Voxel> voxels;
    for (int x = 0; x < 10; ++x) {
        voxels.emplace_back(x, 0, 0);
    }

    LabelOverlap overlap;
    overlap.setPToOtherLabelImagePointer(segment_puzzler::DenseImageStorage<SegmentIdType>::fromImage(refinementImage));
    overlap.compute(voxels);
    overlap.compute(voxels);

    if (overlap.labelWithLargestOverlap != 10 ||
        std::abs(overlap.largestOverlapFraction - 0.5) > 1e-12 ||
        std::abs(overlap.largestNonZeroOverlapFraction - 0.5) > 1e-12 ||
        overlap.labelWithSecondLargestNonZeroOverlap != 20 ||
        std::abs(overlap.secondLargestNonZeroOverlapFraction - 0.3) > 1e-12 ||
        overlap.values.size() != 1 || overlap.values.front() != 10.0F) {
        return failTest(
            "Label overlap should report the largest fraction and the second-largest non-zero-label fraction.");
    }

    refinementImage->FillBuffer(0);
    for (int x = 0; x < 4; ++x) {
        refinementImage->SetPixel({x, 0, 0}, 30);
    }
    overlap.compute(voxels);
    if (overlap.labelWithLargestOverlap != 0 ||
        std::abs(overlap.largestNonZeroOverlapFraction - 0.4) > 1e-12 ||
        overlap.labelWithSecondLargestNonZeroOverlap != -1 ||
        overlap.secondLargestNonZeroOverlapFraction != 0.0) {
        return failTest(
            "One non-zero label below dominant background should not be reported as a second label.");
    }
    refinementImage->FillBuffer(0);
    overlap.compute(voxels);
    if (overlap.largestNonZeroOverlapFraction != 0.0) {
        return failTest("Background-only overlap should reset the largest non-zero fraction to zero.");
    }
    return 0;
}

int testRefinementMergeSkipsBackground() {
    for (SegmentIdType background : {0u, 255u}) {
        auto working = makeImage(3, 1, 1);
        working->SetPixel({1, 0, 0}, 1);
        working->SetPixel({2, 0, 0}, 2);
        auto fixture = buildGraphFixture(working);
        auto refinement = makeImage(3, 1, 1);
        refinement->FillBuffer(background);
        itkSignal<SegmentIdType> signal(refinement, false);
        signal.volumeContext = std::make_shared<volume_io::VolumeContext>();
        signal.volumeContext->background = background;
        fixture.graphBase->pSelectedRefinement = signal.imageStorage;
        fixture.graphBase->pSelectedRefinementSignal = &signal;

        fixture.graph->mergeSegmentsWithRefinement();
        if (fixture.graph->workingNodes.size() != 2)
            return failTest("Refinement background merged adjacent supervoxels");

        signal.imageStorage->FillBuffer(background == 0 ? 7 : 0);
        fixture.graph->mergeSegmentsWithRefinement();
        if (fixture.graph->workingNodes.size() != 1)
            return failTest("Shared foreground refinement did not merge adjacent supervoxels");
    }
    return 0;
}

int testRefinementOverlapTransferTransfersAllAboveThreshold() {
    auto workingImage = makeImage(32, 1, 1);
    for (int x = 0; x < 10; ++x) workingImage->SetPixel({x, 0, 0}, 1);
    for (int x = 11; x < 21; ++x) workingImage->SetPixel({x, 0, 0}, 2);
    for (int x = 22; x < 32; ++x) workingImage->SetPixel({x, 0, 0}, 3);

    auto refinementImage = makeImage(32, 1, 1);
    for (int x = 0; x < 8; ++x) refinementImage->SetPixel({x, 0, 0}, 100);
    for (int x = 8; x < 10; ++x) refinementImage->SetPixel({x, 0, 0}, 200);
    for (int x = 11; x < 17; ++x) refinementImage->SetPixel({x, 0, 0}, 100);
    for (int x = 22; x < 26; ++x) refinementImage->SetPixel({x, 0, 0}, 400);
    for (int x = 26; x < 29; ++x) refinementImage->SetPixel({x, 0, 0}, 500);

    auto selectedImage = makeImage(32, 1, 1);
    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->pSelectedRefinement = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(refinementImage);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(0) + 1;

    fixture.graph->transferSegmentsWithRefinementOverlap();
    if (countLabel(selectedImage, 0) != 12 ||
        countLabel(selectedImage, 1) != 10 ||
        countLabel(selectedImage, 2) != 10 ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 2 ||
        selectedImage->GetPixel({0, 0, 0}) != 1 ||
        selectedImage->GetPixel({11, 0, 0}) != 2 ||
        selectedImage->GetPixel({22, 0, 0}) != 0) {
        return failTest(
            "All working supervoxels above the threshold should transfer, even when they match the same "
            "refinement label or overlap a second label. Summed overlaps must not satisfy the threshold.");
    }

    selectedImage->FillBuffer(0);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(0) + 1;
    fixture.graph->transferSegmentsWithRefinementOverlap(0.6);
    if (countLabel(selectedImage, 0) != 22 || countLabel(selectedImage, 1) != 10 ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 1 ||
        selectedImage->GetPixel({0, 0, 0}) != 1 ||
        selectedImage->GetPixel({11, 0, 0}) != 0) {
        return failTest("An 80% overlap should pass a 60% threshold, but an exact 60% overlap should not.");
    }

    fixture.graph->transferSegmentsWithRefinementOverlap(0.8);
    if (countLabel(selectedImage, 0) != 22 || countLabel(selectedImage, 1) != 10 ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 1) {
        return failTest("A transfer with no matches should leave the selected segmentation unchanged.");
    }

    refinementImage->FillBuffer(0);
    for (int x = 0; x < 4; ++x) refinementImage->SetPixel({x, 0, 0}, 100);
    selectedImage->FillBuffer(0);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(0) + 1;
    fixture.graph->transferSegmentsWithRefinementOverlap(0.4);
    if (countLabel(selectedImage, 0) != 32 ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 0) {
        return failTest("40% refinement overlap plus 60% background must not exceed a 40% threshold.");
    }
    fixture.graph->transferSegmentsWithRefinementOverlap(0.3);
    if (countLabel(selectedImage, 0) != 22 || countLabel(selectedImage, 1) != 10 ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 1 ||
        selectedImage->GetPixel({9, 0, 0}) != 1) {
        return failTest("40% refinement overlap plus 60% background should transfer the full supervoxel "
                        "at a 30% threshold, while background-only supervoxels remain excluded.");
    }

    auto highestBackgroundWorkingImage = makeImage(6, 1, 1);
    highestBackgroundWorkingImage->FillBuffer(9);
    for (int x = 0; x < 3; ++x) {
        highestBackgroundWorkingImage->SetPixel({x, 0, 0}, 1);
    }
    auto highestBackgroundRefinementImage = makeImage(6, 1, 1);
    auto highestBackgroundSelectedImage = makeImage(6, 1, 1);
    GraphFixture highestBackgroundFixture;
    highestBackgroundFixture.graphBase = std::make_shared<GraphBase>();
    highestBackgroundFixture.graphBase->pWorkingSegmentsImage = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(highestBackgroundWorkingImage);
    highestBackgroundFixture.graph =
        std::make_unique<Graph>(highestBackgroundFixture.graphBase, false);
    highestBackgroundFixture.graphBase->pGraph = highestBackgroundFixture.graph.get();
    highestBackgroundFixture.graph->setPointerToIgnoredSegmentLabels(
        &highestBackgroundFixture.graphBase->ignoredSegmentLabels);
    highestBackgroundFixture.graph->setBackgroundIdStrategy("backgroundIsHighestId");
    highestBackgroundFixture.graph->constructFromVolume(highestBackgroundWorkingImage);
    highestBackgroundFixture.graphBase->pSelectedRefinement = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(highestBackgroundRefinementImage);
    highestBackgroundFixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(highestBackgroundSelectedImage);

    highestBackgroundFixture.graph->transferSegmentsWithRefinementOverlap(0.0);
    if (highestBackgroundFixture.graph->backgroundId != 9 ||
        countLabel(highestBackgroundSelectedImage, 0) != 6) {
        return failTest(
            "Refinement label zero should remain background independently of the working background label.");
    }
    return 0;
}

int testNonOverlappingTransferThresholdAndPriority() {
    auto workingImage = makeImage(40, 1, 1);
    for (int x = 1; x <= 10; ++x) workingImage->SetPixel({x, 0, 0}, 1);
    for (int x = 12; x <= 21; ++x) workingImage->SetPixel({x, 0, 0}, 2);
    for (int x = 23; x <= 32; ++x) workingImage->SetPixel({x, 0, 0}, 3);
    workingImage->SetPixel({34, 0, 0}, 4);
    workingImage->SetPixel({36, 0, 0}, 5);
    auto fixture = buildGraphFixture(workingImage);
    fixture.graphBase->ignoredSegmentLabels.push_back(5);
    const auto workingBefore = copyImageBuffer(workingImage);

    auto selectedImage = makeImage(40, 1, 1);
    selectedImage->SetPixel({12, 0, 0}, 10);
    selectedImage->SetPixel({13, 0, 0}, 20);
    selectedImage->SetPixel({23, 0, 0}, 10);
    selectedImage->SetPixel({24, 0, 0}, 20);
    selectedImage->SetPixel({25, 0, 0}, 30);
    selectedImage->SetPixel({39, 0, 0}, 80);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    const auto selectedBefore = copyImageBuffer(selectedImage);

    for (const double threshold : {0.0, 0.2}) {
        for (const bool preserve : {true, false}) {
            std::copy(selectedBefore.begin(), selectedBefore.end(), selectedImage->GetBufferPointer());
            fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(80) + 1;
            fixture.graph->transferNonOverlappingSegments(threshold, 0, preserve);

            auto expected = selectedBefore;
            for (int x = 1; x <= 10; ++x) expected[x] = 81;
            if (threshold == 0.2) {
                for (int x = 12; x <= 21; ++x) {
                    if (!preserve || expected[x] == 0) expected[x] = 82;
                }
            }
            const SegmentIdType lastLabel = threshold == 0.2 ? 83 : 82;
            expected[34] = lastLabel;
            if (copyImageBuffer(selectedImage) != expected ||
                (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != lastLabel ||
                copyImageBuffer(workingImage) != workingBefore) {
                return failTest("Non-overlapping transfer must sum overlaps across labels, include equality "
                                "and single voxels, respect priority, and exclude ignored working labels.");
            }
        }
    }

    for (const bool preserve : {true, false}) {
        selectedImage->FillBuffer(80);
        selectedImage->SetPixel({34, 0, 0}, 0);
        fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(80) + 1;
        fixture.graph->transferNonOverlappingSegments(1.0, 0, preserve);
        std::vector<SegmentIdType> expected(40, 80);
        if (preserve) {
            expected[34] = 81;
        } else {
            for (int x = 1; x <= 10; ++x) expected[x] = 81;
            for (int x = 12; x <= 21; ++x) expected[x] = 82;
            for (int x = 23; x <= 32; ++x) expected[x] = 83;
            expected[34] = 84;
        }
        if (copyImageBuffer(selectedImage) != expected ||
            (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != (preserve ? 81 : 84)) {
            return failTest("At 100% overlap, fully occupied nodes should only transfer when overwriting.");
        }
        const auto modifiedBefore = selectedImage->GetMTime();
        const auto maximumBefore = (fixture.graphBase->selectedSegmentationContext->nextLabel - 1);
        fixture.graph->transferNonOverlappingSegments(1.0);
        if (copyImageBuffer(selectedImage) != expected || selectedImage->GetMTime() != modifiedBefore ||
            (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != maximumBefore) {
            return failTest("Preserving a fully occupied segmentation must not modify it or consume labels.");
        }
    }
    return 0;
}

int testNonOverlappingTransferDecimalThresholds() {
    auto workingImage = makeImage(1002, 1, 1);
    for (int x = 1; x <= 1000; ++x) workingImage->SetPixel({x, 0, 0}, 1);
    auto fixture = buildGraphFixture(workingImage);
    auto selectedImage = makeImage(1002, 1, 1);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);

    for (const int tenthsOfPercent : {0, 7, 14, 29, 41, 999}) {
        // Use the same percent-to-fraction conversion as the dialog and stored settings.
        const double limit = (tenthsOfPercent / 10.0) / 100.0;
        for (const int occupied : {tenthsOfPercent, tenthsOfPercent + 1}) {
            for (const bool bulk : {false, true}) {
                selectedImage->FillBuffer(0);
                for (int x = 1; x <= occupied; ++x) selectedImage->SetPixel({x, 0, 0}, 10);
                fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(10) + 1;
                const bool shouldTransfer = occupied == tenthsOfPercent;
                if (bulk) {
                    fixture.graph->transferNonOverlappingSegments(limit);
                } else {
                    const auto assigned = fixture.graph->transferNonOverlappingWorkingNodeToSegmentation(1, 0, 0, limit);
                    if (assigned.has_value() != shouldTransfer) {
                        return failTest("Decimal limits must accept equality and reject one extra occupied voxel.");
                    }
                }
                if (countLabel(selectedImage, 11) != (shouldTransfer ? 1000U - occupied : 0U) ||
                    countLabel(selectedImage, 10) != static_cast<std::size_t>(occupied) ||
                    (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != (shouldTransfer ? 11 : 10)) {
                    return failTest("Single and bulk transfer must honor decimal limits without widening zero overlap.");
                }
            }
        }
    }
    return 0;
}

int testNonOverlappingTransferUsesEntireWorkingNodeVolume() {
    auto workingImage = makeImage(7, 1, 1);
    workingImage->SetPixel({1, 0, 0}, 1);
    workingImage->SetPixel({2, 0, 0}, 1);
    workingImage->SetPixel({3, 0, 0}, 2);
    workingImage->SetPixel({4, 0, 0}, 2);
    workingImage->SetPixel({6, 0, 0}, 3);
    auto fixture = buildGraphFixture(workingImage);
    fixture.graph->mergeEdge(fixture.graph->initialLabelPairToTwoSidedInitialEdge.at({1, 2}).get());
    const auto workingBefore = copyImageBuffer(workingImage);
    auto selectedImage = makeImage(7, 1, 1);
    selectedImage->SetPixel({1, 0, 0}, 10);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(10) + 1;
    const auto selectedBefore = copyImageBuffer(selectedImage);

    fixture.graph->transferNonOverlappingSegments(0.25, 4);
    if (copyImageBuffer(selectedImage) != selectedBefore ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 10) {
        return failTest("Volume must be strictly greater than the threshold.");
    }
    fixture.graph->transferNonOverlappingSegments(0.25, 3);
    const std::vector<SegmentIdType> expected{0, 10, 11, 11, 11, 0, 0};
    if (copyImageBuffer(selectedImage) != expected ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 11 ||
        copyImageBuffer(workingImage) != workingBefore || fixture.graph->workingNodes.size() != 2) {
        return failTest("Volume and overlap must use all initial nodes in a working node before clipping.");
    }
    return 0;
}

int testNonOverlappingTransferUsesZeroAsSelectedBackground() {
    auto workingImage = makeImage(4, 1, 1);
    workingImage->FillBuffer(9);
    workingImage->SetPixel({1, 0, 0}, 1);
    workingImage->SetPixel({2, 0, 0}, 2);
    GraphFixture fixture;
    fixture.graphBase = std::make_shared<GraphBase>();
    fixture.graphBase->pWorkingSegmentsImage = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(workingImage);
    fixture.graph = std::make_unique<Graph>(fixture.graphBase, false);
    fixture.graphBase->pGraph = fixture.graph.get();
    fixture.graph->setPointerToIgnoredSegmentLabels(&fixture.graphBase->ignoredSegmentLabels);
    fixture.graph->setBackgroundIdStrategy("backgroundIsHighestId");
    fixture.graph->constructFromVolume(workingImage);
    auto selectedImage = makeImage(4, 1, 1);
    selectedImage->SetPixel({2, 0, 0}, 9);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(9) + 1;

    fixture.graph->transferNonOverlappingSegments(0.0);
    if (copyImageBuffer(selectedImage) != std::vector<SegmentIdType>{0, 10, 9, 0} ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 10) {
        return failTest("Selected label zero is free; a non-zero working background ID is occupied in the target.");
    }
    return 0;
}

int testNonOverlappingTransferRejectsInvalidInputWithoutMutation() {
    auto workingImage = makeImage(4, 1, 1);
    workingImage->SetPixel({1, 0, 0}, 1);
    workingImage->SetPixel({2, 0, 0}, 2);
    auto fixture = buildGraphFixture(workingImage);
    auto selectedImage = makeImage(4, 1, 1);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(10) + 1;
    const auto selectedBefore = copyImageBuffer(selectedImage);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    const std::array<std::pair<double, double>, 7> invalidThresholds{{
        {-0.1, 0}, {1.1, 0}, {nan, 0}, {infinity, 0}, {0, -1}, {0, nan}, {0, infinity}}};
    for (const auto &[overlap, volume] : invalidThresholds) {
        bool threw = false;
        try {
            fixture.graph->transferNonOverlappingSegments(overlap, volume);
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        if (!threw || copyImageBuffer(selectedImage) != selectedBefore ||
            (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 10) {
            return failTest("Invalid thresholds must be rejected without mutation.");
        }
    }

    fixture.graphBase->pSelectedSegmentation = nullptr;
    fixture.graph->transferNonOverlappingSegments(0.0);
    auto incompatibleImage = makeImage(3, 1, 1);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(incompatibleImage);
    fixture.graph->transferNonOverlappingSegments(0.0);
    if (countLabel(incompatibleImage, 0) != 3 || (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 10) {
        return failTest("Missing or incompatible target images must not consume labels or change pixels.");
    }
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->pWorkingSegmentsImage = nullptr;
    fixture.graph->transferNonOverlappingSegments(0.0);
    fixture.graphBase->pWorkingSegmentsImage = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(workingImage);
    if (copyImageBuffer(selectedImage) != selectedBefore ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 10) {
        return failTest("Missing working image must leave segmentation unchanged.");
    }

    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(std::numeric_limits<SegmentIdType>::max() - 1) + 1;
    fixture.graph->transferNonOverlappingSegments(0.0);
    if (copyImageBuffer(selectedImage) != selectedBefore ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != std::numeric_limits<SegmentIdType>::max() - 1) {
        return failTest("Insufficient label IDs must fail before any non-overlapping node is transferred.");
    }

    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(10) + 1;
    fixture.graph->initialNodes.at(2)->voxels.emplace_back(100, 0, 0);
    bool threw = false;
    try {
        fixture.graph->transferNonOverlappingSegments(0.0);
    } catch (const std::invalid_argument &) {
        threw = true;
    }
    if (!threw || copyImageBuffer(selectedImage) != selectedBefore ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 10) {
        return failTest("Invalid voxel coordinates must be rejected before image access or batch writes.");
    }
    return 0;
}

int testNonOverlappingTransferAtPosition() {
    using Rejection = Graph::NonOverlappingTransferRejection;
    Rejection rejection = Rejection::None;
    auto workingImage = makeImage(7, 1, 1);
    workingImage->SetPixel({1, 0, 0}, 1);
    workingImage->SetPixel({2, 0, 0}, 1);
    workingImage->SetPixel({3, 0, 0}, 2);
    workingImage->SetPixel({4, 0, 0}, 2);
    workingImage->SetPixel({6, 0, 0}, 3);
    auto fixture = buildGraphFixture(workingImage);
    fixture.graph->mergeEdge(fixture.graph->initialLabelPairToTwoSidedInitialEdge.at({1, 2}).get());
    auto selectedImage = makeImage(7, 1, 1);
    selectedImage->SetPixel({1, 0, 0}, 10);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(10) + 1;
    const auto before = copyImageBuffer(selectedImage);

    for (const auto &position : std::array<std::array<int, 3>, 4>{{
             {{-1, 0, 0}}, {{7, 0, 0}}, {{1, 1, 0}}, {{0, 0, 0}}}}) {
        rejection = Rejection::OverlapExceeded;
        if (fixture.graph->transferNonOverlappingWorkingNodeToSegmentation(
                position[0], position[1], position[2], 1.0, true, &rejection) || rejection != Rejection::None) {
            return failTest("Clicks outside the image or on background must not transfer nodes.");
        }
    }
    if (fixture.graph->transferNonOverlappingWorkingNodeToSegmentation(4, 0, 0, 0.24, true, &rejection) ||
        rejection != Rejection::OverlapExceeded ||
        copyImageBuffer(selectedImage) != before || (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 10) {
        return failTest("Rejected single-node transfers must not consume labels or transfer other candidates.");
    }
    for (const double invalid : {-0.1, 1.1, std::numeric_limits<double>::quiet_NaN()}) {
        bool threw = false;
        try {
            fixture.graph->transferNonOverlappingWorkingNodeToSegmentation(4, 0, 0, invalid);
        } catch (const std::invalid_argument &) {
            threw = true;
        }
        if (!threw || copyImageBuffer(selectedImage) != before) {
            return failTest("Single-node transfers must use the shared threshold validation.");
        }
    }

    // A malformed unrelated node must not be inspected by the single-node path.
    const auto originalVoxels = fixture.graph->initialNodes.at(3)->voxels;
    fixture.graph->initialNodes.at(3)->voxels.emplace_back(100, 0, 0);
    const auto assigned = fixture.graph->transferNonOverlappingWorkingNodeToSegmentation(4, 0, 0, 0.25, true, &rejection);
    if (assigned != std::optional<SegmentIdType>{11} || rejection != Rejection::None ||
        copyImageBuffer(selectedImage) != std::vector<SegmentIdType>{0, 10, 11, 11, 11, 0, 0}) {
        return failTest("A click must transfer the entire merged working node with inclusive overlap and preservation.");
    }
    const auto preserved = copyImageBuffer(selectedImage);
    for (const double threshold : {0.0, 1.0}) {
        if (fixture.graph->transferNonOverlappingWorkingNodeToSegmentation(4, 0, 0, threshold, true, &rejection) ||
            rejection != Rejection::NoEmptyVoxels || copyImageBuffer(selectedImage) != preserved ||
            (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 11) {
            return failTest("Full nodes must report no empty voxels before overlap, without mutation or consumed labels.");
        }
    }
    const auto overwritten = fixture.graph->transferNonOverlappingWorkingNodeToSegmentation(2, 0, 0, 1.0, false, &rejection);
    if (overwritten != std::optional<SegmentIdType>{12} || rejection != Rejection::None ||
        copyImageBuffer(selectedImage) != std::vector<SegmentIdType>{0, 12, 12, 12, 12, 0, 0}) {
        return failTest("Single-node transfers must honor the overwrite setting without transferring other nodes.");
    }
    fixture.graph->initialNodes.at(3)->voxels = originalVoxels;
    fixture.graphBase->ignoredSegmentLabels.push_back(3);
    if (fixture.graph->transferNonOverlappingWorkingNodeToSegmentation(6, 0, 0, 0.0, true, &rejection) ||
        rejection != Rejection::None ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 12) {
        return failTest("Single-node transfer must skip ignored source labels.");
    }
    return 0;
}

int testBatchTransferPreservesExistingSegmentation() {
    auto workingImage = makeImage(5, 1, 1);
    workingImage->SetPixel({1, 0, 0}, 1);
    workingImage->SetPixel({2, 0, 0}, 2);
    workingImage->SetPixel({3, 0, 0}, 2);
    auto fixture = buildGraphFixture(workingImage);
    auto selectedImage = makeImage(5, 1, 1);
    selectedImage->SetPixel({1, 0, 0}, 10);
    selectedImage->SetPixel({2, 0, 0}, 20);
    fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<dataType::SegmentIdType>::fromImage(selectedImage);
    fixture.graphBase->selectedSegmentationContext->nextLabel = std::uint64_t(20) + 1;

    const auto assigned = fixture.graph->transferWorkingNodesToSegmentation({1, 2}, true);
    const std::vector<SegmentIdType> expected{0, 10, 20, 21, 0};
    if (assigned != std::vector<SegmentIdType>{21} || copyImageBuffer(selectedImage) != expected ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 21) {
        return failTest("Preserving batch transfer must skip occupied nodes and label only free voxels.");
    }
    if (!fixture.graph->transferWorkingNodesToSegmentation({1, 2}, true).empty() ||
        (fixture.graphBase->selectedSegmentationContext->nextLabel - 1) != 21) {
        return failTest("A preserving batch with no free voxels must not consume labels.");
    }
    const auto overwritten = fixture.graph->transferWorkingNodesToSegmentation({1, 2});
    if (overwritten != std::vector<SegmentIdType>{22, 23} ||
        copyImageBuffer(selectedImage) != std::vector<SegmentIdType>{0, 22, 23, 23, 0}) {
        return failTest("Existing batch callers must still overwrite entire working nodes by default.");
    }
    return 0;
}

int testCompressedGraphEdits() {
    using Rle = segment_puzzler::StreamVByteImageStorage<SegmentIdType>;
    auto makeFixture = [](bool compressed) {
        auto image = makeImage(8, 6, 20);
        for (int z = 1; z < 19; ++z) for (int y = 1; y < 5; ++y)
            for (int x = 1; x < 7; ++x) image->SetPixel({x, y, z}, x < 4 ? 1 : 2);
        auto fixture = buildGraphFixture(image);
        if (compressed) {
            fixture.graphBase->pWorkingSegmentsImage = Rle::fromImage(*image);
            for (auto &[label, node] : fixture.graph->initialNodes)
                node->setSegmentPointer(fixture.graphBase->pWorkingSegmentsImage);
            fixture.graphBase->pSelectedSegmentation = Rle::create(*image);
        } else {
            fixture.graphBase->pSelectedSegmentation = segment_puzzler::DenseImageStorage<SegmentIdType>::create(*image);
        }
        return fixture;
    };
    auto dense = makeFixture(false), compressed = makeFixture(true);
    const auto same = [&] {
        for (auto member : {&GraphBase::pWorkingSegmentsImage, &GraphBase::pSelectedSegmentation, &GraphBase::pEdgesInitialSegmentsImage}) {
            const auto left = dense.graphBase.get()->*member;
            const auto right = compressed.graphBase.get()->*member;
            auto a = left->denseRegion(left->GetLargestPossibleRegion());
            auto b = right->denseRegion(right->GetLargestPossibleRegion());
            if (copyImageBuffer(a) != copyImageBuffer(b)) return false;
        }
        return dense.graph->initialNodes.size() == compressed.graph->initialNodes.size() &&
               dense.graph->workingNodes.size() == compressed.graph->workingNodes.size();
    };
    for (auto *fixture : {&dense, &compressed}) {
        fixture->graph->mergeEdge(fixture->graph->initialLabelPairToTwoSidedInitialEdge.at({1, 2}).get());
        const auto merged = fixture->graph->workingNodes.begin()->first;
        if (fixture->graph->transferWorkingNodesToSegmentation({merged}, true).size() != 1)
            return failTest("Compressed graph transfer failed");
        fixture->graph->splitWorkingNodeIntoInitialNodes(merged);
    }
    if (!same()) return failTest("Compressed merge, transfer or unmerge differs");
    auto refinement = makeImage(8, 6, 20);
    refinement->SetPixel({3, 2, 1}, 9); refinement->SetPixel({4, 2, 1}, 9);
    for (auto *fixture : {&dense, &compressed}) {
        dataType::SegmentsStorage::Pointer source = Rle::fromImage(*refinement);
        itkSignal<SegmentIdType> signal(source, false);
        fixture->graphBase->pSelectedRefinement = source;
        fixture->graphBase->pSelectedRefinementSignal = &signal;
        const auto expectedLabel = fixture->graph->nextFreeId;
        fixture->graph->refineWithSelectedRefinementAtPosition(3, 2, 1);
        fixture->graphBase->pSelectedRefinementSignal = nullptr;
        if (fixture->graphBase->pWorkingSegmentsImage->GetPixel({3, 2, 1}) != expectedLabel)
            return failTest("Compressed refinement failed");
        if (fixture->graph->deleteSegmentationLabels({1}) != 432)
            return failTest("Compressed deletion changed the voxel count");
    }
    return same() ? 0 : failTest("Compressed refinement or deletion differs");
}


using SplitStats = segment_puzzler::connected_components::ConnectedComponentSplitStats;
using Storage = dataType::SegmentsStorage;

class RunsOnlyStorage final : public Storage {
public:
    using Pointer = itk::SmartPointer<RunsOnlyStorage>;
    itkNewMacro(RunsOnlyStorage);
    Storage::Pointer source;
    bool fragmentRuns = false;
    const itk::ImageBase<3> *imageInformation() const override { return source->imageInformation(); }
    std::size_t storedBytes() const override { return source->storedBytes(); }
    LabelStatisticsMap labelStatistics() const override { return source->labelStatistics(); }
    SegmentIdType GetPixel(const Index &) const override { throw std::runtime_error("Per-voxel storage read"); }
    void readRegion(const Region &, SegmentIdType *, std::size_t) const override { throw std::runtime_error("Dense storage read"); }
    void forEachRun(const Region &region, const RunVisitor &visit) const override {
        source->forEachRun(region, [&](const Index &start, std::size_t length, SegmentIdType label) {
            for (std::size_t offset = 0; offset < length;) {
                const auto count = fragmentRuns ? std::min<std::size_t>(3, length - offset) : length;
                auto index = start; index[0] += itk::IndexValueType(offset);
                visit(index, count, label); offset += count;
            }
        });
    }
    void FillBuffer(SegmentIdType) override { throw std::runtime_error("Unexpected fill"); }
    void fillRegion(const Region &, SegmentIdType) override { throw std::runtime_error("Unexpected region fill"); }
    void setVoxelValues(const std::vector<Index> &, SegmentIdType) override { throw std::runtime_error("Per-voxel write"); }
    void writeRegion(const Region &, const SegmentIdType *, std::size_t) override { throw std::runtime_error("Dense storage write"); }
    void fillVoxelRanges(const std::vector<VoxelRange> &ranges) override {
        if (!ranges.empty()) {
            auto first = ranges.front().start[2], last = first;
            for (const auto &range : ranges) {
                first = std::min(first, range.start[2]); last = std::max(last, range.start[2]);
            }
            if (last - first >= 16) throw std::runtime_error("Write batch exceeds 16 planes");
        }
        source->fillVoxelRanges(ranges);
    }
};

using ReferenceComponents = std::map<SegmentIdType, std::vector<std::vector<std::size_t>>>;

template<typename Include>
ReferenceComponents referenceComponents(const ImagePointer &image, Storage::Region region,
                                       ConnectivityStencil connectivity, Include include) {
    ReferenceComponents result;
    if (!region.Crop(image->GetLargestPossibleRegion())) return result;
    const auto pixels = copyImageBuffer(image);
    std::vector<bool> visited(pixels.size());
    for (std::size_t seed = 0; seed < pixels.size(); ++seed) {
        if (visited[seed] || !include(pixels[seed]) || !region.IsInside(image->ComputeIndex(seed))) continue;
        std::vector<std::size_t> component{seed};
        visited[seed] = true;
        for (std::size_t current = 0; current < component.size(); ++current) {
            const auto index = image->ComputeIndex(component[current]);
            for (int z = -1; z <= 1; ++z) for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
                const auto distance = std::abs(x) + std::abs(y) + std::abs(z);
                if (distance == 0 || (connectivity == ConnectivityStencil::SixConnected && distance != 1)) continue;
                auto neighbor = index; neighbor[0] += x; neighbor[1] += y; neighbor[2] += z;
                if (!region.IsInside(neighbor)) continue;
                const auto offset = image->ComputeOffset(neighbor);
                if (!visited[offset] && pixels[offset] == pixels[seed]) {
                    visited[offset] = true; component.push_back(offset);
                }
            }
        }
        result[pixels[seed]].push_back(std::move(component));
    }
    return result;
}

std::pair<SplitStats, std::vector<SegmentIdType>> referenceSplit(
    const ImagePointer &image, const ConnectedComponentSplitOptions &options) {
    auto pixels = copyImageBuffer(image);
    SplitStats stats;
    for (auto label : pixels) if (!options.ignoredLabels.count(label)) stats.maxLabel = std::max(stats.maxLabel, label);
    stats.nextFreeLabel = std::max(options.nextFreeLabel, std::uint64_t(stats.maxLabel) + 1);
    auto components = referenceComponents(image, image->GetLargestPossibleRegion(), options.connectivity,
        [&](SegmentIdType label) { return !options.ignoredLabels.count(label) &&
            (options.includedLabels.empty() || options.includedLabels.count(label)); });
    stats.labelsVisited = components.size();
    for (auto &[label, parts] : components) {
        std::sort(parts.begin(), parts.end(), [](const auto &a, const auto &b) {
            return a.size() == b.size() ? a.front() < b.front() : a.size() > b.size();
        });
        auto &labels = stats.finalLabelsByOriginalLabel[label];
        labels.push_back(label);
        stats.labelsSplit += parts.size() > 1;
        for (std::size_t i = 1; i < parts.size(); ++i) {
            while (stats.nextFreeLabel <= std::numeric_limits<SegmentIdType>::max() &&
                   options.ignoredLabels.count(static_cast<SegmentIdType>(stats.nextFreeLabel))) ++stats.nextFreeLabel;
            if (stats.nextFreeLabel > std::numeric_limits<SegmentIdType>::max()) throw std::overflow_error("Reference ID exhaustion");
            const auto next = static_cast<SegmentIdType>(stats.nextFreeLabel++);
            labels.push_back(next); stats.maxLabel = std::max(stats.maxLabel, next);
            ++stats.componentsCreated; stats.voxelsRelabeled += parts[i].size();
            for (auto offset : parts[i]) pixels[offset] = next;
        }
    }
    return {stats, pixels};
}

int testRunComponentsAgainstReference() {
    try {
        std::mt19937 random(731);
        for (auto size : {Storage::Image::SizeType{13, 9, 1}, Storage::Image::SizeType{1, 9, 5},
                          Storage::Image::SizeType{13, 1, 1}, Storage::Image::SizeType{9, 7, 37}}) {
            for (unsigned sample = 0; sample < 8; ++sample) {
                const auto background = sample % 2 ? std::numeric_limits<SegmentIdType>::max() : SegmentIdType(0);
                auto image = Storage::Image::New();
                image->SetRegions(Storage::Region({-7, -3, -5}, size));
                image->Allocate();
                const std::array<SegmentIdType, 5> palette{background, 1, 2, 17, 4000000000U};
                const auto count = image->GetBufferedRegion().GetNumberOfPixels();
                auto *pixels = image->GetBufferPointer();
                for (std::size_t i = 0; i < count; ++i)
                    pixels[i] = sample == 0 ? background : sample == 1 ? 17 :
                        (i % size[0] && random() % 3) ? pixels[i - 1] : palette[random() % palette.size()];
                for (auto connectivity : {ConnectivityStencil::SixConnected, ConnectivityStencil::Full}) {
                    ConnectedComponentSplitOptions options;
                    options.connectivity = connectivity;
                    options.ignoredLabels = {background, 4000000001U};
                    if (sample > 1 && sample % 3 == 1) options.includedLabels = {1, 2};
                    if (sample % 3 == 2) options.includedLabels = {123};
                    const auto [expectedStats, expectedPixels] = referenceSplit(image, options);
                    for (unsigned variant = 0; variant < 3; ++variant) {
                        auto storage = RunsOnlyStorage::New();
                        if (variant == 0) {
                            auto copy = Storage::Image::New(); copy->CopyInformation(image);
                            copy->SetRegions(image->GetLargestPossibleRegion()); copy->Allocate();
                            std::copy_n(pixels, count, copy->GetBufferPointer());
                            storage->source = segment_puzzler::DenseImageStorage<SegmentIdType>::fromImage(copy);
                        } else storage->source = segment_puzzler::StreamVByteImageStorage<SegmentIdType>::fromImage(*image);
                        storage->fragmentRuns = variant == 2;
                        std::unordered_map<SegmentIdType, Storage::Region> regions;
                        auto roi = image->GetLargestPossibleRegion();
                        roi.SetSize(0, std::max<itk::SizeValueType>(1, size[0] / 2));
                        for (auto label : palette) regions.emplace(label, roi);
                        regions.emplace(123, Storage::Region({999, 999, 999}, {2, 2, 2}));
                        const auto actualCounts = countConnectedComponentsByLabelInRegions(storage, regions, connectivity);
                        for (const auto &[label, region] : regions) {
                            const auto reference = referenceComponents(image, region, connectivity,
                                [targetLabel = label](SegmentIdType value) { return value == targetLabel; });
                            const auto found = reference.find(label);
                            if (actualCounts.at(label) != (found == reference.end() ? 0 : found->second.size()))
                                return failTest("Run-based component counts differ from voxel BFS.");
                        }
                        const auto actual = splitDisconnectedLabelComponentsInPlace(storage, options);
                        const auto dense = storage->source->denseRegion(storage->GetLargestPossibleRegion());
                        if (copyImageBuffer(dense) != expectedPixels || actual.labelsVisited != expectedStats.labelsVisited ||
                            actual.labelsSplit != expectedStats.labelsSplit || actual.componentsCreated != expectedStats.componentsCreated ||
                            actual.voxelsRelabeled != expectedStats.voxelsRelabeled || actual.maxLabel != expectedStats.maxLabel ||
                            actual.nextFreeLabel != expectedStats.nextFreeLabel ||
                            actual.finalLabelsByOriginalLabel != expectedStats.finalLabelsByOriginalLabel)
                            return failTest("Run-based split differs from voxel BFS, including deterministic label allocation.");
                        if (splitDisconnectedLabelComponentsInPlace(storage, options).changed())
                            return failTest("Repeated connected-component split changed the image.");
                    }
                }
            }
        }
        auto image = makeImage(7, 1, 1);
        image->SetPixel({0, 0, 0}, 1); image->SetPixel({2, 0, 0}, 1); image->SetPixel({4, 0, 0}, 1);
        auto storage = RunsOnlyStorage::New();
        storage->source = segment_puzzler::StreamVByteImageStorage<SegmentIdType>::fromImage(*image);
        ConnectedComponentSplitOptions options; options.ignoredLabels = {0};
        options.nextFreeLabel = std::numeric_limits<SegmentIdType>::max();
        bool exhausted = false;
        try { splitDisconnectedLabelComponentsInPlace(storage, options); }
        catch (const std::overflow_error &) { exhausted = true; }
        if (!exhausted || copyImageBuffer(storage->source->denseRegion(storage->GetLargestPossibleRegion())) != copyImageBuffer(image))
            return failTest("RLE label exhaustion changed the image.");
    } catch (const std::exception &error) { return failTest(error.what()); }
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);

    if (int result = testRunComponentsAgainstReference()) return result;

    if (int result = testUtilityConnectivityModes()) {
        return result;
    }
    if (int result = testSeededComponentTraversal()) {
        return result;
    }
    if (int result = testFindPresentLabelsUsesCandidateSet()) {
        return result;
    }
    if (int result = testUtilityLargestComponentKeepsOriginalLabel()) {
        return result;
    }
    if (int result = testUtilityIgnoresBackground()) {
        return result;
    }
    if (int result = testUtilityLimitsSplitToIncludedLabels()) {
        return result;
    }
    if (int result = testUtilityPreflightsLabelExhaustion()) {
        return result;
    }
    if (int result = testGraphPreservesMergesAndSplitsWorkingOutput()) {
        return result;
    }
    if (int result = testInsertionBesideMergedNeighbor()) return result;
    if (int result = testDisconnectedRepairUsesWorkingConnectivity()) return result;
    if (int result = testDetachMiddleInitialNode()) return result;
    if (int result = testEnsureReusesExactSelectedComponent()) {
        return result;
    }
    if (int result = testEnsureInsertsDifferentSelectedGeometry()) {
        return result;
    }
    if (int result = testEnsureHandlesNoForegroundAndInconsistentWorkingNode()) {
        return result;
    }
    if (int result = testRefinementSynchronizesOverwrittenNodeMetadata()) {
        return result;
    }
    if (int result = testRefinementPrevalidationAndRoiStayMutationFree()) {
        return result;
    }
    if (int result = testAutomaticSixConnected3DSplitPreparation()) {
        return result;
    }
    if (int result = testRunwiseSegmentationDelete()) return result;
    if (int result = testBulkSegmentationDeleteUsesOneGraphOperation()) {
        return result;
    }
    if (int result = testSelectedSegmentationLabelsBelowVoxelCountUsesExclusiveThreshold()) {
        return result;
    }
    if (int result = testNeighborMergeChoosesSmallestExactNeighbor()) {
        return result;
    }
    if (int result = testNeighborMergeChoosesLargestExactNeighbor()) {
        return result;
    }
    if (int result = testNeighborMergeDefaultsToMostConnectedNeighbor()) {
        return result;
    }
    if (int result = testMostConnectedMergeRefreshesSparseColorPresentation()) {
        return result;
    }
    if (int result = testMostConnectedNeighborUsesStableLabelTieBreak()) {
        return result;
    }
    if (int result = testNeighborMergeRejectsInvalidSelectionWithoutMutation()) {
        return result;
    }
    if (int result = testNeighborMergeRequiresConfirmationBeforeInsertion()) {
        return result;
    }
    if (int result = testNeighborMergeRepairsWorkingNodeSplitByInsertion()) {
        return result;
    }
    if (int result = testNeighborMergeCountPreflightRejectsDifferentVoxelSet()) {
        return result;
    }
    if (int result = testNeighborMergeCombinesSelectedChainsOnce()) {
        return result;
    }
    if (int result = testNeighborMergeDeduplicatesMutualSelection()) {
        return result;
    }
    if (int result = testNeighborMergePropagatesOnlyNewSmallLabels()) {
        return result;
    }
    if (int result = testNeighborMergeSkipsIsolatedAndRecoversDisconnectedLabels()) {
        return result;
    }
    if (int result = testLabelOverlapReportsLargestAndSecondNonZeroOverlap()) {
        return result;
    }
    if (int result = testRefinementMergeSkipsBackground()) return result;
    if (int result = testRefinementOverlapTransferTransfersAllAboveThreshold()) {
        return result;
    }
    if (int result = testNonOverlappingTransferThresholdAndPriority()) {
        return result;
    }
    if (int result = testNonOverlappingTransferDecimalThresholds()) {
        return result;
    }
    if (int result = testNonOverlappingTransferUsesEntireWorkingNodeVolume()) {
        return result;
    }
    if (int result = testNonOverlappingTransferUsesZeroAsSelectedBackground()) {
        return result;
    }
    if (int result = testNonOverlappingTransferRejectsInvalidInputWithoutMutation()) {
        return result;
    }
    if (int result = testBatchTransferPreservesExistingSegmentation()) {
        return result;
    }
    if (int result = testNonOverlappingTransferAtPosition()) {
        return result;
    }

    if (int result = testSelectedLabelSplitUsesGlobalIds()) return result;
    if (int result = testCompressedGraphEdits()) return result;
    std::cout << "Connected component split tests passed.\n";
    return 0;
}
