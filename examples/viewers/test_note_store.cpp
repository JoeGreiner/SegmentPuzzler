#include "src/notes/NoteStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <cmath>
#include <iostream>

using namespace segment_puzzler::notes;

namespace {

int g_failures = 0;

void expect(bool condition, const char *message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        ++g_failures;
    }
}

void testJsonRoundTrip() {
    QTemporaryDir tempDir;
    expect(tempDir.isValid(), "temporary dir should be valid");

    const QString rawPath = QDir(tempDir.path()).filePath(QStringLiteral("data/raw.nrrd"));
    const QString segPath = QDir(tempDir.path()).filePath(QStringLiteral("data/seg.nrrd"));
    const QString notesPath = QDir(tempDir.path()).filePath(QStringLiteral("review.spnotes.json"));

    NoteStore store;
    NoteEntry entry;
    entry.text = QStringLiteral("Possible under-segmentation\nCheck cell boundary");
    entry.voxel = {312, 488, 74};
    entry.referenceSource = rawPath;
    entry.labelsAtVoxel.segmentation = 42;
    entry.labelsAtVoxel.working = 118;

    NoteLayerState imgLayer;
    imgLayer.name = QStringLiteral("raw");
    imgLayer.kind = LayerKind::Image;
    imgLayer.path = rawPath;
    imgLayer.visible = true;
    imgLayer.alpha = 203;
    imgLayer.colorHex = QStringLiteral("#ffffff");
    imgLayer.blendMode = QStringLiteral("additive");
    imgLayer.range = IntensityRange{12.5, 1840.25};

    NoteLayerState segLayer;
    segLayer.name = QStringLiteral("seg");
    segLayer.kind = LayerKind::Segmentation;
    segLayer.path = segPath;
    segLayer.visible = true;
    segLayer.alpha = 153;
    segLayer.labelRenderMode = QStringLiteral("boundaries");
    segLayer.outlineWidth = 3;

    entry.layers = {imgLayer, segLayer};
    const QString id = store.addNote(entry);
    expect(id == QStringLiteral("n-001"), "first note id should be n-001");
    expect(store.isDirty(), "store should be dirty after add");

    QString err;
    expect(store.saveToFile(notesPath, &err), "saveToFile should succeed");
    expect(!store.isDirty(), "store should be clean after save");

    NoteStore loaded;
    expect(loaded.loadFromFile(notesPath, &err), "loadFromFile should succeed");
    expect(!loaded.isDirty(), "loaded store should be clean");
    expect(loaded.count() == 1, "loaded store should have 1 note");

    const NoteEntry &roundTripped = loaded.notes().front();
    expect(roundTripped.id == QStringLiteral("n-001"), "id preserved");
    expect(roundTripped.text == entry.text, "multiline text preserved");
    expect(roundTripped.voxel == entry.voxel, "voxel preserved");
    expect(roundTripped.referenceSource == rawPath, "referenceSource preserved");
    expect(roundTripped.labelsAtVoxel.segmentation == 42, "segmentation label preserved");
    expect(roundTripped.labelsAtVoxel.working == 118, "working label preserved");
    expect(roundTripped.layers.size() == 2, "two layers preserved");
    expect(roundTripped.layers[0].alpha == 203, "lossless raw alpha preserved");
    expect(roundTripped.layers[0].relativePath == QStringLiteral("data/raw.nrrd"), "relativePath saved");
    expect(roundTripped.layers[0].range.has_value()
               && std::abs(roundTripped.layers[0].range->lower - 12.5) < 1e-6
               && std::abs(roundTripped.layers[0].range->upper - 1840.25) < 1e-6,
           "intensity range preserved");
    expect(roundTripped.layers[1].labelRenderMode == QStringLiteral("boundaries"), "labelRenderMode preserved");
    expect(roundTripped.layers[1].outlineWidth == 3, "outlineWidth preserved");

    const QString nextId = loaded.addNote(NoteEntry{{}, {}, QStringLiteral("Second"), {1, 2, 3}, {}, {}, {}});
    expect(nextId == QStringLiteral("n-002"), "next ID counter should advance past loaded notes");
}

void testRelocatedProjectPreservesRelativePathOnResave() {
    QTemporaryDir tempDir;
    expect(tempDir.isValid(), "temporary dir should be valid");

    // Simulate a project moved from /old_machine/proj to tempDir/moved_proj.
    const QString movedDir = QDir(tempDir.path()).filePath(QStringLiteral("moved_proj"));
    expect(QDir().mkpath(QDir(movedDir).filePath(QStringLiteral("data"))), "create moved data dir");
    const QString movedRaw = QDir(movedDir).filePath(QStringLiteral("data/raw.nrrd"));
    {
        QFile f(movedRaw);
        expect(f.open(QIODevice::WriteOnly), "create moved raw file");
        f.write("stub");
    }

    const QString notesPath = QDir(movedDir).filePath(QStringLiteral("review.spnotes.json"));
    {
        QFile f(notesPath);
        expect(f.open(QIODevice::WriteOnly), "write relocated notes json");
        f.write(R"({
          "schemaVersion": 1,
          "notes": [{
            "id": "n-001",
            "createdAt": "2026-01-01T00:00:00Z",
            "text": "Moved project note",
            "voxel": [1, 2, 3],
            "layers": [{
              "name": "raw",
              "kind": "image",
              "path": "/old_machine/proj/data/raw.nrrd",
              "relativePath": "data/raw.nrrd",
              "visible": true,
              "alpha": 255
            }]
          }]
        })");
    }

    NoteStore store;
    QString err;
    expect(store.loadFromFile(notesPath, &err), "load relocated notes");
    expect(store.saveToFile(notesPath, &err), "resave relocated notes");

    NoteStore reloaded;
    expect(reloaded.loadFromFile(notesPath, &err), "reload resaved notes");
    expect(reloaded.count() == 1 && reloaded.notes()[0].layers.size() == 1, "one layer after resave");
    expect(reloaded.notes()[0].layers[0].relativePath == QStringLiteral("data/raw.nrrd"),
           "relativePath preserved after resaving relocated project");
}

void testCropConversion() {
    const VoxelCoord cropStart{100, 200, 50};
    const VoxelCoord localDims{64, 64, 32};

    const VoxelCoord full = localToFullVoxel({10, 20, 5}, cropStart);
    expect(full == VoxelCoord({110, 220, 55}), "localToFullVoxel adds cropStart");

    const auto localOk = fullToLocalVoxel(full, cropStart, localDims);
    expect(localOk.has_value() && *localOk == VoxelCoord({10, 20, 5}), "fullToLocalVoxel roundtrips in-bounds");

    // Out-of-bounds on any single axis must return nullopt (preventing partial pane jumps).
    expect(!fullToLocalVoxel({99, 220, 55}, cropStart, localDims).has_value(), "below cropStart X rejected");
    expect(!fullToLocalVoxel({164, 220, 55}, cropStart, localDims).has_value(), "at/above max X rejected");
    expect(!fullToLocalVoxel({110, 220, 82}, cropStart, localDims).has_value(), "at/above max Z rejected");
}

void testLayerMatchingRgbAndDuplicatePaths() {
    // Saved: 3 RGB channels with identical path + segmentation & supervoxels sharing a path + 1 renamed + 1 missing.
    std::vector<NoteLayerState> saved;
    for (const QString &ch : {QStringLiteral("em [R]"), QStringLiteral("em [G]"), QStringLiteral("em [B]")}) {
        NoteLayerState s;
        s.name = ch;
        s.kind = LayerKind::Image;
        s.path = QStringLiteral("/alice/proj/em.nrrd");
        saved.push_back(s);
    }
    NoteLayerState savedSv;
    savedSv.name = QStringLiteral("labels");
    savedSv.kind = LayerKind::Supervoxels;
    savedSv.path = QStringLiteral("/alice/proj/seg.nrrd");
    saved.push_back(savedSv);

    NoteLayerState savedSeg;
    savedSeg.name = QStringLiteral("labels");
    savedSeg.kind = LayerKind::Segmentation;
    savedSeg.path = QStringLiteral("/alice/proj/seg.nrrd");
    saved.push_back(savedSeg);

    NoteLayerState savedRenamed;
    savedRenamed.name = QStringLiteral("old_boundary_name");
    savedRenamed.kind = LayerKind::Boundary;
    savedRenamed.path = QStringLiteral("/alice/proj/mem.nrrd");
    saved.push_back(savedRenamed);

    NoteLayerState savedMissing;
    savedMissing.name = QStringLiteral("not_loaded");
    savedMissing.kind = LayerKind::Refinement;
    savedMissing.path = QStringLiteral("/alice/proj/ref.nrrd");
    saved.push_back(savedMissing);

    // Live on Bob's machine (different root dir, reversed RGB order, renamed boundary).
    std::vector<LayerCandidate> live = {
        {QStringLiteral("em [B]"), LayerKind::Image, QStringLiteral("/bob/data/em.nrrd")},
        {QStringLiteral("em [G]"), LayerKind::Image, QStringLiteral("/bob/data/em.nrrd")},
        {QStringLiteral("em [R]"), LayerKind::Image, QStringLiteral("/bob/data/em.nrrd")},
        {QStringLiteral("labels"), LayerKind::Segmentation, QStringLiteral("/bob/data/seg.nrrd")},
        {QStringLiteral("labels"), LayerKind::Supervoxels, QStringLiteral("/bob/data/seg.nrrd")},
        {QStringLiteral("new_boundary_name"), LayerKind::Boundary, QStringLiteral("/bob/data/mem.nrrd")}
    };

    const LayerMatchResult res = matchSavedLayers(saved, live);
    expect(res.matchedCandidateIndices.size() == saved.size(), "match vector size equals saved size");
    expect(res.matchedCandidateIndices[0] == 2, "RGB [R] matched distinctly");
    expect(res.matchedCandidateIndices[1] == 1, "RGB [G] matched distinctly");
    expect(res.matchedCandidateIndices[2] == 0, "RGB [B] matched distinctly");
    expect(res.matchedCandidateIndices[3] == 4, "Supervoxels matched by kind, not Segmentation");
    expect(res.matchedCandidateIndices[4] == 3, "Segmentation matched by kind, not Supervoxels");
    expect(res.matchedCandidateIndices[5] == 5, "Renamed single-channel layer matched by unique kind+filename");
    expect(res.matchedCandidateIndices[6] == -1, "Missing layer unmatched");
    expect(res.missingLayers.size() == 1 && res.missingLayers.front() == QStringLiteral("not_loaded"),
           "Missing layer reported");
    expect(res.ambiguousLayers.isEmpty(), "No false ambiguity");

    // Ambiguity check: two live layers with identical kind & filename and different names from saved.
    std::vector<NoteLayerState> savedAmb = {{QStringLiteral("mystery"), LayerKind::Image, QStringLiteral("/a/rgb.nrrd")}};
    std::vector<LayerCandidate> liveAmb = {
        {QStringLiteral("rgb [R]"), LayerKind::Image, QStringLiteral("/b/rgb.nrrd")},
        {QStringLiteral("rgb [G]"), LayerKind::Image, QStringLiteral("/b/rgb.nrrd")}
    };
    const LayerMatchResult ambRes = matchSavedLayers(savedAmb, liveAmb);
    expect(ambRes.matchedCandidateIndices[0] == -1, "Ambiguous match skipped");
    expect(ambRes.ambiguousLayers.size() == 1, "Ambiguous layer reported");
}

void testMarkdownFormatting() {
    NoteEntry entry;
    entry.id = QStringLiteral("n-007");
    entry.voxel = {10, 20, 30};
    entry.text = QStringLiteral("Check merge here");
    entry.labelsAtVoxel.segmentation = 5;

    NoteLayerState visibleImg;
    visibleImg.name = QStringLiteral("raw");
    visibleImg.kind = LayerKind::Image;
    visibleImg.visible = true;
    visibleImg.alpha = 255;
    visibleImg.blendMode = QStringLiteral("additive");
    visibleImg.colorHex = QStringLiteral("#ffffff");
    visibleImg.range = IntensityRange{0.0, 255.0};

    NoteLayerState hiddenLayer;
    hiddenLayer.name = QStringLiteral("hidden_mem");
    hiddenLayer.kind = LayerKind::Boundary;
    hiddenLayer.visible = false;

    entry.layers = {visibleImg, hiddenLayer};

    const QString md = formatNotesAsMarkdown({entry});
    expect(md.contains(QStringLiteral("### Note n-007 — (10, 20, 30)")), "Markdown header contains id and xyz");
    expect(md.contains(QStringLiteral("segmentation=5")), "Markdown contains label id");
    expect(md.contains(QStringLiteral("Check merge here")), "Markdown contains note text");
    expect(md.contains(QStringLiteral("`raw`")), "Markdown lists active layer");
    expect(!md.contains(QStringLiteral("hidden_mem")), "Markdown omits hidden layers");

    NoteMarkdownHeader header;
    header.notesFilePath = QStringLiteral("/proj/WGA_notes.json");
    header.volumeDims = VoxelCoord{512, 512, 128};
    header.cropOffset = VoxelCoord{10, 20, 5};
    NoteLayerState img;
    img.name = QStringLiteral("WGA");
    img.kind = LayerKind::Image;
    img.path = QStringLiteral("/proj/WGA.nrrd");
    NoteLayerState seg;
    seg.name = QStringLiteral("Segmentation");
    seg.kind = LayerKind::Segmentation;
    NoteLayerState edges;
    edges.name = QStringLiteral("Edges");
    edges.kind = LayerKind::Edges;
    header.openLayers = {img, seg, edges};

    const QString mdWithHeader = formatNotesAsMarkdown({entry}, header);
    expect(mdWithHeader.startsWith(QStringLiteral("## SegmentPuzzler Notes")), "Header starts with title");
    expect(mdWithHeader.contains(QStringLiteral("/proj/WGA_notes.json")), "Header includes notes file path");
    expect(mdWithHeader.contains(QStringLiteral("512x512x128 (crop offset: 10, 20, 5)")), "Header includes dims and crop");
    expect(mdWithHeader.contains(QStringLiteral("`WGA` (image): `/proj/WGA.nrrd`")), "Header lists open file path");
    expect(mdWithHeader.contains(QStringLiteral("`Segmentation` (segmentation): (unsaved)")), "Header marks unsaved layer");
    expect(!mdWithHeader.contains(QStringLiteral("`Edges`")), "Header omits synthetic edges layer");
}

void testAutoRecoveryLifecycle() {
    QTemporaryDir tempDir;
    expect(tempDir.isValid(), "recovery temp dir should be valid");
    const QString recoveryDir = QDir(tempDir.path()).filePath(QStringLiteral("recovery"));

    NoteStore store;
    store.setRecoveryDirectoryOverride(recoveryDir);
    store.setRecoveryStem(QStringLiteral("WGA"));
    store.setRecoveryEnabled(true);

    const QString id = store.addNote(NoteEntry{{}, {}, QStringLiteral("Initial text"), {5, 6, 7}, {}, {}, {}});
    expect(store.hasUnsavedRecovery(), "recovery file created on addNote");
    const QString recPath = store.recoveryFilePath();
    expect(QFileInfo(recPath).fileName().startsWith(QStringLiteral("WGA-notes-recovery-")),
           "recovery filename uses dataset stem");

    // Edit note: updates the same recovery file atomically.
    store.updateNoteText(id, QStringLiteral("Updated before crash"));
    expect(store.recoveryFilePath() == recPath, "recovery reuses same generation file in session");

    // Simulate crash recovery in a fresh NoteStore.
    NoteStore recovered;
    QString err;
    expect(recovered.loadFromFile(recPath, &err), "recovery file is valid loadable JSON");
    expect(recovered.count() == 1 && recovered.notes()[0].text == QStringLiteral("Updated before crash"),
           "recovery file preserves latest edit");

    // Disabling recovery while dirty must NOT silently delete unsaved recovery file.
    store.setRecoveryEnabled(false);
    expect(store.hasUnsavedRecovery(), "disabling recovery preserves existing unsaved recovery file");
    store.setRecoveryEnabled(true);

    // Regular save removes the recovery file.
    const QString regularPath = QDir(tempDir.path()).filePath(QStringLiteral("WGA_notes.json"));
    expect(store.saveToFile(regularPath, &err), "regular save succeeds");
    expect(!store.hasUnsavedRecovery() && !QFileInfo::exists(recPath),
           "regular save cleans up recovery file");

    // Deleting the last note of a previously saved file keeps dirty=true and writes an empty recovery snapshot.
    expect(store.removeNotes({id}), "removing last note of saved file succeeds");
    expect(store.isDirty(), "saved file remains dirty after deleting last note");
    expect(store.hasUnsavedRecovery(), "empty recovery snapshot created for deleted last saved note");
    NoteStore recoveredEmpty;
    expect(recoveredEmpty.loadFromFile(store.recoveryFilePath(), &err) && recoveredEmpty.isEmpty(),
           "empty recovery snapshot loads with 0 notes");

    // Saving directly onto the active recovery file must NOT delete the file just saved.
    const QString saveOntoRecPath = store.recoveryFilePath();
    expect(store.saveToFile(saveOntoRecPath, &err), "saving onto active recovery path succeeds");
    expect(QFileInfo::exists(saveOntoRecPath), "saving onto active recovery path must not delete it");
    expect(!store.hasUnsavedRecovery(), "saved recovery path detached from recovery tracking");

    // Loading directly from the active recovery file must NOT delete it either.
    store.addNote(NoteEntry{{}, {}, QStringLiteral("Unsaved before reload"), {2, 3, 4}, {}, {}, {}});
    const QString reloadRecPath = store.recoveryFilePath();
    expect(store.hasUnsavedRecovery(), "new recovery created");
    expect(store.loadFromFile(reloadRecPath, &err), "loading active recovery path succeeds");
    expect(QFileInfo::exists(reloadRecPath), "loading active recovery path must not delete it");
    expect(!store.hasUnsavedRecovery(), "loaded recovery path detached from recovery tracking");

    // Deleting the sole unsaved note clears dirty and removes recovery.
    NoteStore scratch;
    scratch.setRecoveryDirectoryOverride(recoveryDir);
    scratch.setRecoveryEnabled(true);
    const QString tmpId = scratch.addNote(NoteEntry{{}, {}, QStringLiteral("Temp"), {1, 1, 1}, {}, {}, {}});
    const QString tmpRec = scratch.recoveryFilePath();
    expect(scratch.hasUnsavedRecovery(), "scratch recovery exists");
    scratch.removeNotes({tmpId});
    expect(!scratch.isDirty(), "deleting sole unsaved note clears dirty");
    expect(!scratch.hasUnsavedRecovery() && !QFileInfo::exists(tmpRec),
           "deleting sole unsaved note cleans up recovery file");
}

} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    testJsonRoundTrip();
    testRelocatedProjectPreservesRelativePathOnResave();
    testCropConversion();
    testLayerMatchingRgbAndDuplicatePaths();
    testMarkdownFormatting();
    testAutoRecoveryLifecycle();

    if (g_failures > 0) {
        std::cerr << g_failures << " test failure(s)\n";
        return 1;
    }
    std::cout << "test_NoteStore passed\n";
    return 0;
}
