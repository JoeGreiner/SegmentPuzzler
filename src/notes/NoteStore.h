#pragma once

#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace segment_puzzler::notes {

using VoxelCoord = std::array<std::int64_t, 3>;

enum class LayerKind {
    Image,
    Supervoxels,
    Segmentation,
    Boundary,
    Refinement,
    Edges,
    Unknown
};

QString layerKindToString(LayerKind kind);
LayerKind layerKindFromString(const QString &value);

struct IntensityRange {
    double lower = 0.0;
    double upper = 0.0;
};

struct NoteLayerState {
    QString name;
    LayerKind kind = LayerKind::Unknown;
    QString path;
    QString relativePath;
    bool visible = false;
    int alpha = 255;
    std::optional<QString> colorHex;
    std::optional<QString> blendMode;       // "additive" | "over"
    std::optional<IntensityRange> range;
    std::optional<QString> labelRenderMode; // "filled" | "boundaries"
    std::optional<int> outlineWidth;
};

struct NoteLabels {
    std::optional<std::uint64_t> segmentation;
    std::optional<std::uint64_t> working;
};

struct NoteEntry {
    QString id;
    QString createdAt;
    QString text;
    VoxelCoord voxel{{0, 0, 0}}; // Full-volume voxel coordinates (local + cropStart)
    QString referenceSource;
    NoteLabels labelsAtVoxel;
    std::vector<NoteLayerState> layers; // Render order (bottom to top)
};

// Pure coordinate conversion helpers between local (cropped) and full-volume voxel space.
VoxelCoord localToFullVoxel(const VoxelCoord &local, const VoxelCoord &cropStart);
std::optional<VoxelCoord> fullToLocalVoxel(const VoxelCoord &full,
                                           const VoxelCoord &cropStart,
                                           const VoxelCoord &localDims);

struct LayerCandidate {
    QString name;
    LayerKind kind = LayerKind::Unknown;
    QString path;
};

struct LayerMatchResult {
    // Same length as saved layers: index into live candidates, or -1 if unmatched/ambiguous.
    std::vector<int> matchedCandidateIndices;
    QStringList missingLayers;
    QStringList ambiguousLayers;
};

LayerMatchResult matchSavedLayers(const std::vector<NoteLayerState> &saved,
                                  const std::vector<LayerCandidate> &live,
                                  const QString &notesBaseDir = {});

struct NoteMarkdownHeader {
    QString notesFilePath;
    std::vector<NoteLayerState> openLayers;
    std::optional<VoxelCoord> volumeDims;
    std::optional<VoxelCoord> cropOffset;
};

QString formatNotesAsMarkdown(const std::vector<NoteEntry> &notes,
                              const std::optional<NoteMarkdownHeader> &header = std::nullopt);

class NoteStore : public QObject {
    Q_OBJECT
public:
    static constexpr int SchemaVersion = 1;

    explicit NoteStore(QObject *parent = nullptr);

    const std::vector<NoteEntry> &notes() const { return m_notes; }
    bool isEmpty() const { return m_notes.empty(); }
    int count() const { return static_cast<int>(m_notes.size()); }

    const NoteEntry *findById(const QString &id) const;
    int indexOfId(const QString &id) const;

    QString addNote(NoteEntry entry);
    bool updateNoteText(const QString &id, const QString &newText);
    bool removeNotes(const QSet<QString> &ids);

    bool isDirty() const { return m_dirty; }
    QString filePath() const { return m_filePath; }
    QString baseDirectory() const;

    bool saveToFile(const QString &path, QString *errorOut = nullptr);
    bool loadFromFile(const QString &path, QString *errorOut = nullptr);

    void setRecoveryEnabled(bool enabled);
    void setRecoveryStem(const QString &stem);
    void setRecoveryDirectoryOverride(const QString &directory);
    QString recoveryFilePath() const { return m_recoveryFilePath; }
    bool hasUnsavedRecovery() const;
    void refreshRecovery();
    bool discardRecoveryFile();

signals:
    void notesChanged();
    void dirtyChanged(bool dirty);
    void filePathChanged(const QString &path);
    void recoverySaved(const QString &path);
    void recoveryFailed(const QString &error);

private:
    void setDirty(bool dirty);
    void setFilePath(const QString &path);
    QString generateNextId();
    void updateNextIdCounterFromNotes();
    void releaseRecoveryAfterSaveOrLoad(const QString &savedOrLoadedPath);
    bool writeNotesJson(const QString &path,
                        std::vector<NoteEntry> &rebasedNotesOut,
                        QString *errorOut) const;

    std::vector<NoteEntry> m_notes;
    bool m_dirty = false;
    QString m_filePath;
    int m_nextIdNumber = 1;
    bool m_recoveryEnabled = false;
    QString m_recoveryStem;
    QString m_recoveryDirOverride;
    QString m_recoveryFilePath;
};

} // namespace segment_puzzler::notes
