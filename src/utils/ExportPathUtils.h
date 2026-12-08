#ifndef SEGMENTPUZZLER_EXPORTPATHUTILS_H
#define SEGMENTPUZZLER_EXPORTPATHUTILS_H

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QString>
#include <QUuid>

#include <initializer_list>

namespace export_path_utils {

inline QString sanitizedFileNameStem(QString stem) {
    stem = stem.trimmed();
    const QString invalidCharacters = QStringLiteral("<>:\"/\\|?*");
    for (int index = 0; index < stem.size(); ++index) {
        const QChar character = stem.at(index);
        if (character.unicode() < 0x20 || character.unicode() == 0x7f
            || invalidCharacters.contains(character)) {
            stem[index] = QLatin1Char('_');
        }
    }
    while (stem.endsWith(QLatin1Char('.')) || stem.endsWith(QLatin1Char(' '))) {
        stem.chop(1);
    }
    return stem;
}

inline QString sourceStem(const QString &sourcePath) {
    const QFileInfo sourceInfo(sourcePath);
    const QString fileName = sourceInfo.fileName();
    const QString niiGzSuffix = QStringLiteral(".nii.gz");
    if (fileName.endsWith(niiGzSuffix, Qt::CaseInsensitive)) {
        return fileName.left(fileName.size() - niiGzSuffix.size());
    }
    return sourceInfo.completeBaseName();
}

inline QString directoryFromStoredPath(const QString &storedPath) {
    if (storedPath.isEmpty()) {
        return {};
    }

    const QFileInfo storedInfo(storedPath);
    return storedInfo.exists() && storedInfo.isDir()
               ? storedInfo.absoluteFilePath()
               : storedInfo.absolutePath();
}

inline QString suggestedExportPath(const QString &storedDefaultPath,
                                   std::initializer_list<QString> sourcePathsByPriority,
                                   const QString &fallbackStem,
                                   const QString &defaultStem,
                                   const QString &fileNameEnding) {
    QString sourcePath;
    for (const QString &candidate : sourcePathsByPriority) {
        if (!candidate.isEmpty()) {
            sourcePath = candidate;
            break;
        }
    }

    QString directoryPath = sourcePath.isEmpty()
                                ? QString()
                                : QFileInfo(sourcePath).absolutePath();
    if (directoryPath.isEmpty()) {
        directoryPath = directoryFromStoredPath(storedDefaultPath);
    }

    QString stem = sourcePath.isEmpty() ? QString() : sourceStem(sourcePath);
    if (stem.trimmed().isEmpty()) {
        stem = fallbackStem;
    }
    stem = sanitizedFileNameStem(stem);
    if (stem.isEmpty()) {
        stem = sanitizedFileNameStem(defaultStem);
    }

    const QString fileName = stem + fileNameEnding;
    return directoryPath.isEmpty() ? fileName : QDir(directoryPath).filePath(fileName);
}

inline QString withSessionExportDirectory(const QString &suggestedPath,
                                          const QString &lastExportPathThisSession) {
    const QString sessionDir = directoryFromStoredPath(lastExportPathThisSession);
    if (sessionDir.isEmpty()) {
        return suggestedPath;
    }
    return QDir(sessionDir).filePath(QFileInfo(suggestedPath).fileName());
}

inline bool createRecoveryFilePath(const QString &preferredFilePath,
                                   const QString &preferredStem,
                                   const QString &defaultStem,
                                   const QString &recoveryTag,
                                   const QString &extension,
                                   QString &pathOut,
                                   QString &errorOut,
                                   const QString &overrideDirPath = {}) {
    QString recoveryDirectoryPath;
    if (!overrideDirPath.isEmpty()) {
        QDir dir(overrideDirPath);
        if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
            errorOut = QStringLiteral("Could not create the recovery directory: %1").arg(overrideDirPath);
            return false;
        }
        recoveryDirectoryPath = dir.absolutePath();
    } else if (!preferredFilePath.trimmed().isEmpty()) {
        const QDir preferredDir = QFileInfo(preferredFilePath).absoluteDir();
        const QFileInfo preferredInfo(preferredDir.absolutePath());
        if (preferredDir.exists() && preferredInfo.isDir() && preferredInfo.isWritable()) {
            recoveryDirectoryPath = preferredDir.absolutePath();
        }
    }

    if (recoveryDirectoryPath.isEmpty()) {
        const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (appData.trimmed().isEmpty()) {
            errorOut = QStringLiteral("No writable application data directory is available.");
            return false;
        }
        QDir appDataDir(appData);
        if (!appDataDir.mkpath(QStringLiteral("recovery"))) {
            errorOut = QStringLiteral("Could not create the recovery directory: %1")
                           .arg(appDataDir.filePath(QStringLiteral("recovery")));
            return false;
        }
        recoveryDirectoryPath = appDataDir.filePath(QStringLiteral("recovery"));
        const QFileInfo fallbackInfo(recoveryDirectoryPath);
        if (!fallbackInfo.isDir() || !fallbackInfo.isWritable()) {
            errorOut = QStringLiteral("The recovery directory is not writable: %1")
                           .arg(recoveryDirectoryPath);
            return false;
        }
    }

    QString stemSource = preferredStem;
    if (stemSource.trimmed().isEmpty() && !preferredFilePath.trimmed().isEmpty()) {
        stemSource = sourceStem(preferredFilePath);
    }
    QString stem = sanitizedFileNameStem(stemSource);
    stem = sanitizedFileNameStem(stem.left(120));
    if (stem.isEmpty()) {
        stem = defaultStem;
    }

    const QString timestamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
    const QString generation = QUuid::createUuid().toString(QUuid::WithoutBraces);
    pathOut = QDir(recoveryDirectoryPath).filePath(
        QStringLiteral("%1-%2-%3-%4%5").arg(stem, recoveryTag, timestamp, generation, extension));
    return true;
}

} // namespace export_path_utils

#endif // SEGMENTPUZZLER_EXPORTPATHUTILS_H
