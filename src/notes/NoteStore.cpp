#include "src/notes/NoteStore.h"
#include "src/utils/ExportPathUtils.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <algorithm>
#include <cmath>
#include <functional>

namespace segment_puzzler::notes {

namespace {

QString normalizedPathForMatch(const QString &path) {
    if (path.isEmpty()) {
        return {};
    }
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
}

QString resolveLayerPath(const NoteLayerState &layer, const QString &notesBaseDir) {
    if (!layer.relativePath.isEmpty() && !notesBaseDir.isEmpty()) {
        const QString resolved = QDir(notesBaseDir).filePath(layer.relativePath);
        if (QFileInfo::exists(resolved)) {
            return normalizedPathForMatch(resolved);
        }
    }
    if (!layer.path.isEmpty()) {
        return normalizedPathForMatch(layer.path);
    }
    if (!layer.relativePath.isEmpty() && !notesBaseDir.isEmpty()) {
        return normalizedPathForMatch(QDir(notesBaseDir).filePath(layer.relativePath));
    }
    return {};
}

QString layerFileName(const NoteLayerState &layer) {
    if (!layer.path.isEmpty()) {
        return QFileInfo(layer.path).fileName();
    }
    if (!layer.relativePath.isEmpty()) {
        return QFileInfo(layer.relativePath).fileName();
    }
    return {};
}

QString computeRelativePath(const QString &filePath, const QString &baseDir) {
    if (filePath.isEmpty() || baseDir.isEmpty()) {
        return {};
    }
    const QFileInfo fileInfo(filePath);
    if (!fileInfo.isAbsolute()) {
        return QDir::cleanPath(filePath);
    }
    const QString canonFile = fileInfo.canonicalFilePath();
    const QString canonBase = QDir(baseDir).canonicalPath();
    if (!canonFile.isEmpty() && !canonBase.isEmpty()) {
        return QDir(canonBase).relativeFilePath(canonFile);
    }
    return QDir(baseDir).relativeFilePath(fileInfo.absoluteFilePath());
}

QJsonObject serializeLayer(const NoteLayerState &layer) {
    QJsonObject obj;
    obj.insert(QStringLiteral("name"), layer.name);
    obj.insert(QStringLiteral("kind"), layerKindToString(layer.kind));
    if (!layer.path.isEmpty()) {
        obj.insert(QStringLiteral("path"), layer.path);
    }
    if (!layer.relativePath.isEmpty()) {
        obj.insert(QStringLiteral("relativePath"), layer.relativePath);
    }
    obj.insert(QStringLiteral("visible"), layer.visible);
    obj.insert(QStringLiteral("alpha"), std::clamp(layer.alpha, 0, 255));
    if (layer.colorHex.has_value()) {
        obj.insert(QStringLiteral("color"), *layer.colorHex);
    }
    if (layer.blendMode.has_value()) {
        obj.insert(QStringLiteral("blend"), *layer.blendMode);
    }
    if (layer.range.has_value()) {
        QJsonArray rangeArr;
        rangeArr.append(layer.range->lower);
        rangeArr.append(layer.range->upper);
        obj.insert(QStringLiteral("range"), rangeArr);
    }
    if (layer.labelRenderMode.has_value()) {
        obj.insert(QStringLiteral("view"), *layer.labelRenderMode);
    }
    if (layer.outlineWidth.has_value()) {
        obj.insert(QStringLiteral("outlineWidth"), *layer.outlineWidth);
    }
    return obj;
}

NoteLayerState deserializeLayer(const QJsonObject &obj) {
    NoteLayerState out;
    out.name = obj.value(QStringLiteral("name")).toString();
    out.kind = layerKindFromString(obj.value(QStringLiteral("kind")).toString());
    out.path = obj.value(QStringLiteral("path")).toString();
    out.relativePath = obj.value(QStringLiteral("relativePath")).toString();
    out.visible = obj.value(QStringLiteral("visible")).toBool(false);
    if (const QJsonValue v = obj.value(QStringLiteral("alpha")); v.isDouble()) {
        out.alpha = std::clamp(v.toInt(255), 0, 255);
    }
    if (const QJsonValue v = obj.value(QStringLiteral("color")); v.isString()) {
        out.colorHex = v.toString();
    }
    if (const QJsonValue v = obj.value(QStringLiteral("blend")); v.isString()) {
        out.blendMode = v.toString();
    }
    if (const QJsonValue v = obj.value(QStringLiteral("range")); v.isArray()) {
        const QJsonArray rangeArr = v.toArray();
        if (rangeArr.size() == 2 && rangeArr.at(0).isDouble() && rangeArr.at(1).isDouble()) {
            out.range = IntensityRange{rangeArr.at(0).toDouble(), rangeArr.at(1).toDouble()};
        }
    }
    if (const QJsonValue v = obj.value(QStringLiteral("view")); v.isString()) {
        out.labelRenderMode = v.toString();
    }
    if (const QJsonValue v = obj.value(QStringLiteral("outlineWidth")); v.isDouble()) {
        out.outlineWidth = v.toInt();
    }
    return out;
}

QJsonObject serializeNote(const NoteEntry &note) {
    QJsonObject obj;
    obj.insert(QStringLiteral("id"), note.id);
    obj.insert(QStringLiteral("createdAt"), note.createdAt);
    obj.insert(QStringLiteral("text"), note.text);

    QJsonArray voxelArr;
    voxelArr.append(static_cast<qint64>(note.voxel[0]));
    voxelArr.append(static_cast<qint64>(note.voxel[1]));
    voxelArr.append(static_cast<qint64>(note.voxel[2]));
    obj.insert(QStringLiteral("voxel"), voxelArr);

    if (!note.referenceSource.isEmpty()) {
        obj.insert(QStringLiteral("referenceSource"), note.referenceSource);
    }

    if (note.labelsAtVoxel.segmentation.has_value() || note.labelsAtVoxel.working.has_value()) {
        QJsonObject labelsObj;
        if (note.labelsAtVoxel.segmentation.has_value()) {
            labelsObj.insert(QStringLiteral("segmentation"),
                             static_cast<qint64>(*note.labelsAtVoxel.segmentation));
        }
        if (note.labelsAtVoxel.working.has_value()) {
            labelsObj.insert(QStringLiteral("working"),
                             static_cast<qint64>(*note.labelsAtVoxel.working));
        }
        obj.insert(QStringLiteral("labelsAtVoxel"), labelsObj);
    }

    QJsonArray layersArr;
    for (const auto &layer : note.layers) {
        layersArr.append(serializeLayer(layer));
    }
    obj.insert(QStringLiteral("layers"), layersArr);
    return obj;
}

bool deserializeNote(const QJsonObject &obj, NoteEntry &out, QString *errorOut) {
    out = NoteEntry{};
    out.id = obj.value(QStringLiteral("id")).toString();
    out.createdAt = obj.value(QStringLiteral("createdAt")).toString();
    out.text = obj.value(QStringLiteral("text")).toString();
    out.referenceSource = obj.value(QStringLiteral("referenceSource")).toString();

    const QJsonValue voxelVal = obj.value(QStringLiteral("voxel"));
    if (!voxelVal.isArray()) {
        if (errorOut != nullptr) {
            *errorOut = QStringLiteral("Note '%1' is missing a valid 'voxel' array.").arg(out.id);
        }
        return false;
    }
    const QJsonArray voxelArr = voxelVal.toArray();
    if (voxelArr.size() != 3 || !voxelArr.at(0).isDouble() || !voxelArr.at(1).isDouble() || !voxelArr.at(2).isDouble()) {
        if (errorOut != nullptr) {
            *errorOut = QStringLiteral("Note '%1' must have 3 numeric voxel coordinates.").arg(out.id);
        }
        return false;
    }
    out.voxel = {
        static_cast<std::int64_t>(std::llround(voxelArr.at(0).toDouble())),
        static_cast<std::int64_t>(std::llround(voxelArr.at(1).toDouble())),
        static_cast<std::int64_t>(std::llround(voxelArr.at(2).toDouble()))
    };

    if (const QJsonValue labelsVal = obj.value(QStringLiteral("labelsAtVoxel")); labelsVal.isObject()) {
        const QJsonObject labelsObj = labelsVal.toObject();
        if (const QJsonValue v = labelsObj.value(QStringLiteral("segmentation")); v.isDouble() && v.toDouble() >= 0.0) {
            out.labelsAtVoxel.segmentation = static_cast<std::uint64_t>(std::llround(v.toDouble()));
        }
        if (const QJsonValue v = labelsObj.value(QStringLiteral("working")); v.isDouble() && v.toDouble() >= 0.0) {
            out.labelsAtVoxel.working = static_cast<std::uint64_t>(std::llround(v.toDouble()));
        }
    }

    if (const QJsonValue layersVal = obj.value(QStringLiteral("layers")); layersVal.isArray()) {
        const QJsonArray layersArr = layersVal.toArray();
        out.layers.reserve(static_cast<size_t>(layersArr.size()));
        for (const QJsonValue &val : layersArr) {
            if (val.isObject()) {
                out.layers.push_back(deserializeLayer(val.toObject()));
            }
        }
    }

    return true;
}

} // namespace

QString layerKindToString(LayerKind kind) {
    switch (kind) {
    case LayerKind::Image:
        return QStringLiteral("image");
    case LayerKind::Supervoxels:
        return QStringLiteral("supervoxels");
    case LayerKind::Segmentation:
        return QStringLiteral("segmentation");
    case LayerKind::Boundary:
        return QStringLiteral("boundary");
    case LayerKind::Refinement:
        return QStringLiteral("refinement");
    case LayerKind::Edges:
        return QStringLiteral("edges");
    case LayerKind::Unknown:
        return QStringLiteral("unknown");
    }
    return QStringLiteral("unknown");
}

LayerKind layerKindFromString(const QString &value) {
    const QString lowered = value.trimmed().toLower();
    if (lowered == QStringLiteral("image")) return LayerKind::Image;
    if (lowered == QStringLiteral("supervoxels")) return LayerKind::Supervoxels;
    if (lowered == QStringLiteral("segmentation")) return LayerKind::Segmentation;
    if (lowered == QStringLiteral("boundary")) return LayerKind::Boundary;
    if (lowered == QStringLiteral("refinement")) return LayerKind::Refinement;
    if (lowered == QStringLiteral("edges")) return LayerKind::Edges;
    return LayerKind::Unknown;
}

VoxelCoord localToFullVoxel(const VoxelCoord &local, const VoxelCoord &cropStart) {
    return {
        local[0] + cropStart[0],
        local[1] + cropStart[1],
        local[2] + cropStart[2]
    };
}

std::optional<VoxelCoord> fullToLocalVoxel(const VoxelCoord &full,
                                           const VoxelCoord &cropStart,
                                           const VoxelCoord &localDims) {
    VoxelCoord local{
        full[0] - cropStart[0],
        full[1] - cropStart[1],
        full[2] - cropStart[2]
    };
    for (size_t axis = 0; axis < 3; ++axis) {
        if (localDims[axis] <= 0 || local[axis] < 0 || local[axis] >= localDims[axis]) {
            return std::nullopt;
        }
    }
    return local;
}

LayerMatchResult matchSavedLayers(const std::vector<NoteLayerState> &saved,
                                  const std::vector<LayerCandidate> &live,
                                  const QString &notesBaseDir) {
    LayerMatchResult result;
    result.matchedCandidateIndices.assign(saved.size(), -1);

    std::vector<bool> used(live.size(), false);
    std::vector<QString> liveNormalizedPaths(live.size());
    std::vector<QString> liveFileNames(live.size());
    for (size_t i = 0; i < live.size(); ++i) {
        liveNormalizedPaths[i] = normalizedPathForMatch(live[i].path);
        liveFileNames[i] = live[i].path.isEmpty() ? QString() : QFileInfo(live[i].path).fileName();
    }

    auto tryUniqueMatch = [&](size_t savedIdx, const auto &predicate, bool &wasAmbiguous) -> bool {
        wasAmbiguous = false;
        int matchIdx = -1;
        for (size_t j = 0; j < live.size(); ++j) {
            if (used[j]) {
                continue;
            }
            if (predicate(j)) {
                if (matchIdx != -1) {
                    wasAmbiguous = true;
                    return false;
                }
                matchIdx = static_cast<int>(j);
            }
        }
        if (matchIdx != -1) {
            result.matchedCandidateIndices[savedIdx] = matchIdx;
            used[static_cast<size_t>(matchIdx)] = true;
            return true;
        }
        return false;
    };

    std::vector<bool> ambiguousFlags(saved.size(), false);
    auto runPass = [&](const auto &makeMatcher) {
        for (size_t i = 0; i < saved.size(); ++i) {
            if (result.matchedCandidateIndices[i] != -1 || ambiguousFlags[i]) {
                continue;
            }
            auto matcher = makeMatcher(saved[i]);
            if (!matcher.has_value()) {
                continue;
            }
            bool ambiguous = false;
            if (!tryUniqueMatch(i, *matcher, ambiguous) && ambiguous) {
                ambiguousFlags[i] = true;
            }
        }
    };

    // Pass 1: exact kind + name + normalized path (disambiguates RGB channels and duplicate filenames).
    runPass([&](const NoteLayerState &layer) -> std::optional<std::function<bool(size_t)>> {
        const QString resolvedPath = resolveLayerPath(layer, notesBaseDir);
        if (resolvedPath.isEmpty()) return std::nullopt;
        return [&, resolvedPath, kind = layer.kind, name = layer.name](size_t j) {
            return live[j].kind == kind && live[j].name == name && liveNormalizedPaths[j] == resolvedPath;
        };
    });

    // Pass 2: exact kind + name (handles relocated directories while preserving RGB "[R]"/"[G]"/"[B]" identity).
    runPass([&](const NoteLayerState &layer) -> std::optional<std::function<bool(size_t)>> {
        if (layer.name.isEmpty()) return std::nullopt;
        return [&, kind = layer.kind, name = layer.name](size_t j) {
            return live[j].kind == kind && live[j].name == name;
        };
    });

    // Pass 3: unique kind + filename fallback (for renamed single-channel layers; skips if ambiguous like RGB).
    runPass([&](const NoteLayerState &layer) -> std::optional<std::function<bool(size_t)>> {
        const QString fname = layerFileName(layer);
        if (fname.isEmpty()) return std::nullopt;
        return [&, kind = layer.kind, fname](size_t j) {
            return live[j].kind == kind && liveFileNames[j] == fname;
        };
    });

    for (size_t i = 0; i < saved.size(); ++i) {
        if (result.matchedCandidateIndices[i] != -1) {
            continue;
        }
        const QString label = !saved[i].name.isEmpty() ? saved[i].name : layerFileName(saved[i]);
        if (ambiguousFlags[i]) {
            result.ambiguousLayers.append(label);
        } else {
            result.missingLayers.append(label);
        }
    }

    return result;
}

namespace {

QString formatMarkdownHeader(const NoteMarkdownHeader &header) {
    QStringList lines;
    lines << QStringLiteral("## SegmentPuzzler Notes");

    if (!header.notesFilePath.isEmpty()) {
        lines << QStringLiteral("- **Notes file:** `%1`").arg(header.notesFilePath);
    }

    if (header.volumeDims.has_value()
        && (*header.volumeDims)[0] > 0
        && (*header.volumeDims)[1] > 0
        && (*header.volumeDims)[2] > 0) {
        QString volLine = QStringLiteral("- **Volume:** %1x%2x%3")
                              .arg((*header.volumeDims)[0])
                              .arg((*header.volumeDims)[1])
                              .arg((*header.volumeDims)[2]);
        if (header.cropOffset.has_value()
            && ((*header.cropOffset)[0] != 0
                || (*header.cropOffset)[1] != 0
                || (*header.cropOffset)[2] != 0)) {
            volLine += QStringLiteral(" (crop offset: %1, %2, %3)")
                           .arg((*header.cropOffset)[0])
                           .arg((*header.cropOffset)[1])
                           .arg((*header.cropOffset)[2]);
        }
        lines << volLine;
    }

    QStringList openFileLines;
    for (const auto &layer : header.openLayers) {
        if (layer.kind == LayerKind::Edges) {
            continue;
        }
        const QString sourceDesc = layer.path.isEmpty()
            ? QStringLiteral("(unsaved)")
            : QStringLiteral("`%1`").arg(layer.path);
        openFileLines << QStringLiteral("  - `%1` (%2): %3")
                             .arg(layer.name, layerKindToString(layer.kind), sourceDesc);
    }
    if (!openFileLines.isEmpty()) {
        lines << QStringLiteral("- **Open files:**");
        lines << openFileLines;
    }

    return lines.join(QLatin1Char('\n'));
}

QString formatNoteAsMarkdown(const NoteEntry &note) {
    QStringList lines;
    lines << QStringLiteral("### Note %1 — (%2, %3, %4)")
                 .arg(note.id)
                 .arg(note.voxel[0])
                 .arg(note.voxel[1])
                 .arg(note.voxel[2]);

    if (!note.referenceSource.isEmpty()) {
        lines << QStringLiteral("- **Source:** `%1`").arg(QFileInfo(note.referenceSource).fileName());
    }

    if (note.labelsAtVoxel.segmentation.has_value() || note.labelsAtVoxel.working.has_value()) {
        QStringList labelParts;
        if (note.labelsAtVoxel.segmentation.has_value()) {
            labelParts << QStringLiteral("segmentation=%1").arg(*note.labelsAtVoxel.segmentation);
        }
        if (note.labelsAtVoxel.working.has_value()) {
            labelParts << QStringLiteral("working=%1").arg(*note.labelsAtVoxel.working);
        }
        lines << QStringLiteral("- **Labels at voxel:** %1").arg(labelParts.join(QStringLiteral(", ")));
    }

    const QString trimmedText = note.text.trimmed();
    if (!trimmedText.isEmpty()) {
        if (trimmedText.contains(QLatin1Char('\n'))) {
            lines << QStringLiteral("- **Note:**");
            for (const QString &textLine : trimmedText.split(QLatin1Char('\n'))) {
                lines << QStringLiteral("  > %1").arg(textLine);
            }
        } else {
            lines << QStringLiteral("- **Note:** %1").arg(trimmedText);
        }
    }

    QStringList activeLayerLines;
    for (const auto &layer : note.layers) {
        if (!layer.visible) {
            continue;
        }
        QStringList attrs;
        attrs << layerKindToString(layer.kind);
        const int opacityPct = static_cast<int>(std::lround((static_cast<double>(layer.alpha) / 255.0) * 100.0));
        attrs << QStringLiteral("opacity %1%").arg(opacityPct);
        if (layer.blendMode.has_value()) {
            attrs << *layer.blendMode;
        }
        if (layer.colorHex.has_value()) {
            attrs << QStringLiteral("color `%1`").arg(*layer.colorHex);
        }
        if (layer.range.has_value()) {
            attrs << QStringLiteral("range `[%1, %2]`")
                         .arg(layer.range->lower, 0, 'g', 6)
                         .arg(layer.range->upper, 0, 'g', 6);
        }
        if (layer.labelRenderMode.has_value()) {
            attrs << *layer.labelRenderMode;
        }
        if (layer.outlineWidth.has_value()
            && layer.labelRenderMode.value_or(QString()) == QStringLiteral("boundaries")) {
            attrs << QStringLiteral("width %1").arg(*layer.outlineWidth);
        }
        activeLayerLines << QStringLiteral("  - `%1` (%2)").arg(layer.name, attrs.join(QStringLiteral(", ")));
    }
    if (!activeLayerLines.isEmpty()) {
        lines << QStringLiteral("- **Active layers:**");
        lines << activeLayerLines;
    }

    return lines.join(QLatin1Char('\n'));
}

} // namespace

QString formatNotesAsMarkdown(const std::vector<NoteEntry> &notes,
                              const std::optional<NoteMarkdownHeader> &header) {
    QStringList blocks;
    if (header.has_value()) {
        blocks << formatMarkdownHeader(*header);
    }
    for (const auto &note : notes) {
        blocks << formatNoteAsMarkdown(note);
    }
    return blocks.join(QStringLiteral("\n\n"));
}

NoteStore::NoteStore(QObject *parent)
    : QObject(parent) {}

const NoteEntry *NoteStore::findById(const QString &id) const {
    const int idx = indexOfId(id);
    if (idx < 0) {
        return nullptr;
    }
    return &m_notes[static_cast<size_t>(idx)];
}

int NoteStore::indexOfId(const QString &id) const {
    for (size_t i = 0; i < m_notes.size(); ++i) {
        if (m_notes[i].id == id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

QString NoteStore::addNote(NoteEntry entry) {
    if (entry.id.isEmpty() || indexOfId(entry.id) >= 0) {
        entry.id = generateNextId();
    }
    if (entry.createdAt.isEmpty()) {
        entry.createdAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    }
    const QString assignedId = entry.id;
    m_notes.push_back(std::move(entry));
    updateNextIdCounterFromNotes();
    setDirty(true);
    refreshRecovery();
    emit notesChanged();
    return assignedId;
}

bool NoteStore::updateNoteText(const QString &id, const QString &newText) {
    const int idx = indexOfId(id);
    if (idx < 0) {
        return false;
    }
    if (m_notes[static_cast<size_t>(idx)].text == newText) {
        return true;
    }
    m_notes[static_cast<size_t>(idx)].text = newText;
    setDirty(true);
    refreshRecovery();
    emit notesChanged();
    return true;
}

bool NoteStore::removeNotes(const QSet<QString> &ids) {
    const auto end = std::remove_if(m_notes.begin(), m_notes.end(),
                                    [&](const NoteEntry &note) { return ids.contains(note.id); });
    if (end == m_notes.end()) {
        return false;
    }
    m_notes.erase(end, m_notes.end());
    setDirty(!m_notes.empty() || !m_filePath.isEmpty());
    refreshRecovery();
    emit notesChanged();
    return true;
}

QString NoteStore::baseDirectory() const {
    if (m_filePath.isEmpty()) {
        return {};
    }
    return QFileInfo(m_filePath).absolutePath();
}

bool NoteStore::writeNotesJson(const QString &path,
                               std::vector<NoteEntry> &rebasedNotesOut,
                               QString *errorOut) const {
    if (path.isEmpty()) {
        if (errorOut != nullptr) {
            *errorOut = QStringLiteral("No file path specified.");
        }
        return false;
    }

    const QString currentBaseDir = baseDirectory();
    const QString saveBaseDir = QFileInfo(path).absolutePath();
    rebasedNotesOut = m_notes;
    for (auto &note : rebasedNotesOut) {
        for (auto &layer : note.layers) {
            const QString effectivePath = resolveLayerPath(layer, currentBaseDir);
            if (!effectivePath.isEmpty()) {
                layer.path = effectivePath;
                layer.relativePath = computeRelativePath(effectivePath, saveBaseDir);
            }
        }
    }

    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), SchemaVersion);

    QJsonArray notesArr;
    for (const auto &note : rebasedNotesOut) {
        notesArr.append(serializeNote(note));
    }
    root.insert(QStringLiteral("notes"), notesArr);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (errorOut != nullptr) {
            *errorOut = file.errorString();
        }
        return false;
    }

    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size() || !file.commit()) {
        if (errorOut != nullptr) {
            *errorOut = file.errorString();
        }
        return false;
    }
    return true;
}

bool NoteStore::saveToFile(const QString &path, QString *errorOut) {
    std::vector<NoteEntry> rebasedNotes;
    if (!writeNotesJson(path, rebasedNotes, errorOut)) {
        return false;
    }

    m_notes = std::move(rebasedNotes);
    setFilePath(path);
    setDirty(false);
    releaseRecoveryAfterSaveOrLoad(path);
    return true;
}

bool NoteStore::loadFromFile(const QString &path, QString *errorOut) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorOut != nullptr) {
            *errorOut = file.errorString();
        }
        return false;
    }

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut != nullptr) {
            *errorOut = parseError.error != QJsonParseError::NoError
                ? parseError.errorString()
                : QStringLiteral("Notes file root must be a JSON object.");
        }
        return false;
    }

    const QJsonObject root = doc.object();
    const int version = root.value(QStringLiteral("schemaVersion")).toInt(0);
    if (version != SchemaVersion) {
        if (errorOut != nullptr) {
            *errorOut = QStringLiteral("Unsupported notes schemaVersion: %1").arg(version);
        }
        return false;
    }

    const QJsonValue notesVal = root.value(QStringLiteral("notes"));
    if (!notesVal.isArray()) {
        if (errorOut != nullptr) {
            *errorOut = QStringLiteral("Notes file is missing a 'notes' array.");
        }
        return false;
    }

    std::vector<NoteEntry> loaded;
    const QJsonArray notesArr = notesVal.toArray();
    loaded.reserve(static_cast<size_t>(notesArr.size()));
    for (const QJsonValue &val : notesArr) {
        if (!val.isObject()) {
            if (errorOut != nullptr) {
                *errorOut = QStringLiteral("Each entry in 'notes' must be a JSON object.");
            }
            return false;
        }
        NoteEntry entry;
        if (!deserializeNote(val.toObject(), entry, errorOut)) {
            return false;
        }
        loaded.push_back(std::move(entry));
    }

    m_notes = std::move(loaded);
    m_nextIdNumber = 1;
    updateNextIdCounterFromNotes();
    // Ensure every loaded note has a unique non-empty ID.
    QSet<QString> seenIds;
    for (auto &note : m_notes) {
        if (note.id.isEmpty() || seenIds.contains(note.id)) {
            note.id = generateNextId();
        }
        seenIds.insert(note.id);
    }

    releaseRecoveryAfterSaveOrLoad(path);
    setFilePath(path);
    setDirty(false);
    emit notesChanged();
    return true;
}

void NoteStore::setRecoveryEnabled(bool enabled) {
    if (m_recoveryEnabled == enabled) {
        return;
    }
    m_recoveryEnabled = enabled;
    if (!m_recoveryEnabled) {
        // Mirror SelectedSegmentationAutosave::cleanup(): never silently delete unsaved recovery data.
        if (!m_dirty) {
            discardRecoveryFile();
        }
        return;
    }
    if (m_dirty) {
        refreshRecovery();
    }
}

void NoteStore::setRecoveryStem(const QString &stem) {
    m_recoveryStem = stem.trimmed();
}

void NoteStore::setRecoveryDirectoryOverride(const QString &directory) {
    m_recoveryDirOverride = directory;
}

bool NoteStore::hasUnsavedRecovery() const {
    return m_dirty && !m_recoveryFilePath.isEmpty() && QFileInfo::exists(m_recoveryFilePath);
}

bool NoteStore::discardRecoveryFile() {
    if (m_recoveryFilePath.isEmpty()) {
        return true;
    }
    const QString path = m_recoveryFilePath;
    if (QFileInfo::exists(path) && !QFile::remove(path)) {
        return false;
    }
    m_recoveryFilePath.clear();
    return true;
}

void NoteStore::releaseRecoveryAfterSaveOrLoad(const QString &savedOrLoadedPath) {
    if (m_recoveryFilePath.isEmpty()) {
        return;
    }
    // If the user explicitly saved onto or loaded the active recovery file itself,
    // detach it from recovery tracking without deleting the file they just chose.
    if (normalizedPathForMatch(savedOrLoadedPath) == normalizedPathForMatch(m_recoveryFilePath)) {
        m_recoveryFilePath.clear();
        return;
    }
    const QString previousRecovery = m_recoveryFilePath;
    if (!discardRecoveryFile()) {
        emit recoveryFailed(
            QStringLiteral("Could not remove superseded notes recovery file: %1").arg(previousRecovery));
        // Still detach so future edits to the new document never overwrite the old recovery file.
        m_recoveryFilePath.clear();
    }
}

void NoteStore::refreshRecovery() {
    if (!m_dirty) {
        if (!discardRecoveryFile()) {
            emit recoveryFailed(tr("Could not remove notes recovery file: %1").arg(m_recoveryFilePath));
        }
        return;
    }
    if (!m_recoveryEnabled) {
        return;
    }

    QString targetPath = m_recoveryFilePath;
    QString error;
    if (targetPath.isEmpty()) {
        const QString stem = !m_filePath.isEmpty()
            ? export_path_utils::sourceStem(m_filePath)
            : m_recoveryStem;
        if (!export_path_utils::createRecoveryFilePath(
                m_filePath,
                stem,
                QStringLiteral("notes"),
                QStringLiteral("notes-recovery"),
                QStringLiteral(".json"),
                targetPath,
                error,
                m_recoveryDirOverride)) {
            emit recoveryFailed(error);
            return;
        }
    }

    std::vector<NoteEntry> unusedRebased;
    if (!writeNotesJson(targetPath, unusedRebased, &error)) {
        // Fallback once to AppDataLocation/recovery if a preferred directory rejected the first write.
        if (m_recoveryFilePath.isEmpty() && m_recoveryDirOverride.isEmpty() && !m_filePath.isEmpty()) {
            QString fallbackPath;
            QString fallbackError;
            if (export_path_utils::createRecoveryFilePath(
                    QString(),
                    export_path_utils::sourceStem(m_filePath),
                    QStringLiteral("notes"),
                    QStringLiteral("notes-recovery"),
                    QStringLiteral(".json"),
                    fallbackPath,
                    fallbackError)
                && writeNotesJson(fallbackPath, unusedRebased, &fallbackError)) {
                m_recoveryFilePath = fallbackPath;
                emit recoverySaved(m_recoveryFilePath);
                return;
            }
        }
        emit recoveryFailed(error);
        return;
    }

    m_recoveryFilePath = targetPath;
    emit recoverySaved(m_recoveryFilePath);
}

void NoteStore::setDirty(bool dirty) {
    if (m_dirty == dirty) {
        return;
    }
    m_dirty = dirty;
    emit dirtyChanged(m_dirty);
}

void NoteStore::setFilePath(const QString &path) {
    if (m_filePath == path) {
        return;
    }
    m_filePath = path;
    emit filePathChanged(m_filePath);
}

QString NoteStore::generateNextId() {
    while (true) {
        const QString candidate = QStringLiteral("n-%1").arg(m_nextIdNumber++, 3, 10, QLatin1Char('0'));
        if (indexOfId(candidate) < 0) {
            return candidate;
        }
    }
}

void NoteStore::updateNextIdCounterFromNotes() {
    static const QRegularExpression re(QStringLiteral("^n-(\\d+)$"));
    for (const auto &note : m_notes) {
        const QRegularExpressionMatch match = re.match(note.id);
        if (match.hasMatch()) {
            bool ok = false;
            const int num = match.captured(1).toInt(&ok);
            if (ok && num >= m_nextIdNumber) {
                m_nextIdNumber = num + 1;
            }
        }
    }
}

} // namespace segment_puzzler::notes
