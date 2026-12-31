/*
    SPDX-FileCopyrightText: 2026 Spectacle Contributors

    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "VideoPlatformHyprland.h"

#include "ExportManager.h"
#include "settings.h"

#include <KLocalizedString>

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QProcess>
#include <QRectF>
#include <QScreen>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <csignal>
#include <limits>
#include <optional>

using namespace Qt::StringLiterals;

namespace
{
struct HyprMonitor {
    int id = -1;
    QString name;
    QRectF logicalRect;
    int activeWorkspaceId = -1;
    bool focused = false;
};

std::optional<QJsonDocument> runSyncHyprctlJson(const QStringList &args, QString *errorMessage = nullptr)
{
    const QString hyprctl = QStandardPaths::findExecutable(u"hyprctl"_s);
    if (hyprctl.isEmpty()) {
        if (errorMessage) {
            *errorMessage = i18n("hyprctl executable not found.");
        }
        return std::nullopt;
    }

    QProcess proc;
    proc.start(hyprctl, args);
    if (!proc.waitForFinished(2000) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        if (errorMessage) {
            const QString err = QString::fromLocal8Bit(proc.readAllStandardError()).trimmed();
            *errorMessage = err.isEmpty() ? i18n("Failed to run hyprctl %1", args.join(u' ')) : err;
        }
        return std::nullopt;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(proc.readAllStandardOutput(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (errorMessage) {
            *errorMessage = i18n("Failed to parse hyprctl JSON output: %1", parseError.errorString());
        }
        return std::nullopt;
    }
    return doc;
}

QList<HyprMonitor> queryMonitors(QString *errorMessage = nullptr)
{
    const auto docOpt = runSyncHyprctlJson({u"-j"_s, u"monitors"_s}, errorMessage);
    if (!docOpt.has_value() || !docOpt->isArray()) {
        return {};
    }

    QList<HyprMonitor> monitors;
    for (const QJsonValue &val : docOpt->array()) {
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject obj = val.toObject();
        if (obj.value(u"disabled"_s).toBool(false)) {
            continue;
        }
        const double scale = obj.value(u"scale"_s).toDouble(1.0);
        const double effectiveScale = (std::isfinite(scale) && scale > 0.0) ? scale : 1.0;
        const int transform = obj.value(u"transform"_s).toInt(0);
        const int rawW = obj.value(u"width"_s).toInt();
        const int rawH = obj.value(u"height"_s).toInt();
        const double w = (transform % 2 != 0) ? (rawH / effectiveScale) : (rawW / effectiveScale);
        const double h = (transform % 2 != 0) ? (rawW / effectiveScale) : (rawH / effectiveScale);

        HyprMonitor m;
        m.id = obj.value(u"id"_s).toInt(-1);
        m.name = obj.value(u"name"_s).toString();
        m.logicalRect = QRectF(obj.value(u"x"_s).toInt(), obj.value(u"y"_s).toInt(), w, h);
        m.activeWorkspaceId = obj.value(u"activeWorkspace"_s).toObject().value(u"id"_s).toInt(-1);
        m.focused = obj.value(u"focused"_s).toBool(false);
        if (!m.name.isEmpty() && w > 0 && h > 0) {
            monitors.append(m);
        }
    }
    return monitors;
}

HyprMonitor monitorForPoint(const QList<HyprMonitor> &monitors, const QPointF &pt)
{
    for (const HyprMonitor &m : monitors) {
        if (m.logicalRect.contains(pt)) {
            return m;
        }
    }
    for (const HyprMonitor &m : monitors) {
        if (m.focused) {
            return m;
        }
    }
    return monitors.constFirst();
}

QString formatEvenGeometry(const QRectF &rect)
{
    const int x = static_cast<int>(std::ceil(rect.x()));
    const int y = static_cast<int>(std::ceil(rect.y()));
    int w = std::max(2, static_cast<int>(std::floor(rect.right())) - x);
    int h = std::max(2, static_cast<int>(std::floor(rect.bottom())) - y);
    // yuv420p/libx264 requires even width and height.
    w = std::max(2, w - (w % 2));
    h = std::max(2, h - (h % 2));
    return QStringLiteral("%1,%2 %3x%4").arg(x).arg(y).arg(w).arg(h);
}

QString runSyncPactl(const QStringList &args)
{
    const QString pactl = QStandardPaths::findExecutable(u"pactl"_s);
    if (pactl.isEmpty()) {
        return {};
    }
    QProcess proc;
    proc.start(pactl, args);
    if (!proc.waitForFinished(1500) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        return {};
    }
    return QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
}
} // namespace

VideoPlatformHyprland::VideoPlatformHyprland(QObject *parent)
    : VideoPlatform(parent)
{
    const auto configuredFormat = static_cast<Format>(Settings::preferredVideoFormat());
    if (!supportedFormats().testFlag(configuredFormat)) {
        Settings::setPreferredVideoFormat(MP4_H264);
    }

    syncAudioOptionsFromCheckboxes();

    connect(Settings::self(), &Settings::videoRecordSystemAudioChanged, this, [this]() {
        if (m_syncingAudioSettings) {
            return;
        }
        m_syncingAudioSettings = true;
        if (Settings::videoRecordSystemAudio()) {
            Settings::setVideoAudioSource(u"default-sink-monitor"_s);
            if (Settings::videoRecordMicrophone()) {
                Settings::setVideoRecordMicrophone(false);
            }
        } else if (Settings::videoAudioSource() == u"default-sink-monitor"_s) {
            Settings::setVideoAudioSource(Settings::videoRecordMicrophone() ? u"default-source"_s : u"none"_s);
        }
        m_syncingAudioSettings = false;
    });

    connect(Settings::self(), &Settings::videoRecordMicrophoneChanged, this, [this]() {
        if (m_syncingAudioSettings) {
            return;
        }
        m_syncingAudioSettings = true;
        if (Settings::videoRecordMicrophone()) {
            Settings::setVideoAudioSource(u"default-source"_s);
            if (Settings::videoRecordSystemAudio()) {
                Settings::setVideoRecordSystemAudio(false);
            }
        } else if (Settings::videoAudioSource() == u"default-source"_s) {
            Settings::setVideoAudioSource(Settings::videoRecordSystemAudio() ? u"default-sink-monitor"_s : u"none"_s);
        }
        m_syncingAudioSettings = false;
    });

    connect(Settings::self(), &Settings::videoAudioSourceChanged, this, [this]() {
        syncAudioOptionsFromCheckboxes();
    });
}

VideoPlatformHyprland::~VideoPlatformHyprland()
{
    if (m_startDelayTimer) {
        m_startDelayTimer->stop();
        m_startDelayTimer->deleteLater();
    }
    if (m_killTimer) {
        m_killTimer->stop();
        m_killTimer->deleteLater();
    }
    if (m_process) {
        m_process->disconnect();
        if (m_process->state() != QProcess::NotRunning) {
            const qint64 pid = m_process->processId();
            if (pid > 0) {
                ::kill(static_cast<pid_t>(pid), SIGINT);
            }
            if (!m_process->waitForFinished(2000) && m_process->state() != QProcess::NotRunning) {
                m_process->kill();
                m_process->waitForFinished(1000);
            }
        }
        m_process->deleteLater();
    }
    if (m_transcodeProcess) {
        m_transcodeProcess->disconnect();
        if (m_transcodeProcess->state() != QProcess::NotRunning) {
            m_transcodeProcess->kill();
            m_transcodeProcess->waitForFinished(1000);
        }
        m_transcodeProcess->deleteLater();
    }
    if (!m_tempCapturePath.isEmpty()) {
        QFile::remove(m_tempCapturePath);
        m_tempCapturePath.clear();
    }
}

void VideoPlatformHyprland::syncAudioOptionsFromCheckboxes()
{
    if (m_syncingAudioSettings) {
        return;
    }
    m_syncingAudioSettings = true;
    const QString src = Settings::videoAudioSource();
    if (src == u"none"_s) {
        Settings::setVideoRecordSystemAudio(false);
        Settings::setVideoRecordMicrophone(false);
    } else if (src == u"default-source"_s) {
        Settings::setVideoRecordSystemAudio(false);
        Settings::setVideoRecordMicrophone(true);
    } else if (src == u"default-sink-monitor"_s || src.endsWith(u".monitor"_s)) {
        Settings::setVideoRecordSystemAudio(true);
        Settings::setVideoRecordMicrophone(false);
    } else if (!src.isEmpty()) {
        Settings::setVideoRecordSystemAudio(false);
        Settings::setVideoRecordMicrophone(true);
    }
    m_syncingAudioSettings = false;
}

VideoPlatform::RecordingModes VideoPlatformHyprland::supportedRecordingModes() const
{
    return RecordingMode::Screen | RecordingMode::Window | RecordingMode::Region;
}

VideoPlatform::Formats VideoPlatformHyprland::supportedFormats() const
{
    Formats formats = Format::MP4_H264 | Format::WebM_VP9;
    static const bool hasFfmpeg = !QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty();
    if (hasFfmpeg) {
        formats |= Format::WebP | Format::Gif;
    }
    return formats;
}

bool VideoPlatformHyprland::isRecordingAudio() const
{
    if (recordingState() == RecordingState::Recording || recordingState() == RecordingState::Rendering) {
        return m_recordingAudio;
    }
    const QString source = Settings::videoAudioSource();
    if (!source.isEmpty()) {
        return source != u"none"_s;
    }
    return Settings::videoRecordSystemAudio() || Settings::videoRecordMicrophone();
}

bool VideoPlatformHyprland::isAvailable()
{
    static const bool available = []() {
        if (qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE")) {
            return false;
        }
        const QString wfRecorderPath = QStandardPaths::findExecutable(u"wf-recorder"_s);
        const QString hyprctlPath = QStandardPaths::findExecutable(u"hyprctl"_s);
        if (wfRecorderPath.isEmpty() || hyprctlPath.isEmpty()) {
            qWarning() << "VideoPlatformHyprland: HYPRLAND_INSTANCE_SIGNATURE is set, but required executables are missing"
                       << "(wf-recorder:" << wfRecorderPath << ", hyprctl:" << hyprctlPath << ")";
            return false;
        }
        qDebug() << "VideoPlatformHyprland: Backend available using wf-recorder:" << wfRecorderPath << "and hyprctl:" << hyprctlPath;
        return true;
    }();
    return available;
}

QString VideoPlatformHyprland::resolveAudioSource()
{
    const QString configured = Settings::videoAudioSource();
    if (configured == u"none"_s) {
        return {};
    }
    if (configured == u"default-sink-monitor"_s || (configured.isEmpty() && Settings::videoRecordSystemAudio())) {
        const QString sink = runSyncPactl({u"get-default-sink"_s});
        if (!sink.isEmpty()) {
            return sink + u".monitor"_s;
        }
        return {};
    }
    if (configured == u"default-source"_s || (configured.isEmpty() && Settings::videoRecordMicrophone())) {
        return runSyncPactl({u"get-default-source"_s});
    }
    return configured;
}

bool VideoPlatformHyprland::mkDirPath(const QUrl &fileUrl)
{
    QDir dir(fileUrl.adjusted(QUrl::RemoveFilename).toLocalFile());
    if (dir.exists() || dir.mkpath(u"."_s)) {
        return true;
    }
    return false;
}

void VideoPlatformHyprland::startRecording(const QUrl &fileUrl, RecordingMode recordingMode, const QVariantMap &options, bool includePointer)
{
    if (recordingMode == NoRecordingModes) {
        Q_EMIT recordingCanceled(i18n("Recording canceled: No recording mode"));
        return;
    }
    if (!supportedRecordingModes().testFlag(recordingMode)) {
        Q_EMIT recordingFailed(i18n("Recording mode is not supported by the Hyprland backend."));
        return;
    }
    if (m_process || m_transcodeProcess || m_startDelayTimer || recordingState() == RecordingState::Recording || recordingState() == RecordingState::Rendering) {
        qWarning() << "VideoPlatformHyprland: Ignoring startRecording because a recording is already active";
        return;
    }
    if (!includePointer) {
        // wf-recorder 0.6.0 always includes the compositor cursor; log if caller requested hiding it.
        qDebug() << "VideoPlatformHyprland: wf-recorder does not support hiding the mouse cursor; recording with pointer visible";
    }

    QStringList targetArgs;
    QString windowTitle;

    switch (recordingMode) {
    case Region: {
        static const auto rectKey = u"rect"_s;
        const QRectF rect = options.value(rectKey).toRectF();
        if (rect.isEmpty()) {
            Q_EMIT regionRequested();
            return;
        }
        targetArgs = {u"-g"_s, formatEvenGeometry(rect)};
        break;
    }
    case Screen: {
        QString queryErr;
        const QList<HyprMonitor> monitors = queryMonitors(&queryErr);
        if (monitors.isEmpty()) {
            Q_EMIT recordingFailed(queryErr.isEmpty() ? i18n("No enabled monitors were reported by hyprctl.") : queryErr);
            return;
        }

        QString selectedName;
        static const auto screenKey = u"screen"_s;
        if (auto *screen = options.value(screenKey).value<QScreen *>()) {
            for (const HyprMonitor &m : monitors) {
                if (m.name == screen->name()) {
                    selectedName = m.name;
                    break;
                }
            }
        }
        if (selectedName.isEmpty()) {
            QPointF cursorPos;
            if (const auto cursorDoc = runSyncHyprctlJson({u"-j"_s, u"cursorpos"_s}); cursorDoc.has_value()) {
                const QJsonObject obj = cursorDoc->object();
                cursorPos = QPointF(obj.value(u"x"_s).toDouble(), obj.value(u"y"_s).toDouble());
            }
            selectedName = monitorForPoint(monitors, cursorPos).name;
        }
        targetArgs = {u"-o"_s, selectedName};
        break;
    }
    case Window: {
        QString queryErr;
        const QList<HyprMonitor> monitors = queryMonitors(&queryErr);
        if (monitors.isEmpty()) {
            Q_EMIT recordingFailed(queryErr.isEmpty() ? i18n("No enabled monitors were reported by hyprctl.") : queryErr);
            return;
        }

        QRectF winRect;
        int winMonitorId = -1;

        if (const auto activeDoc = runSyncHyprctlJson({u"-j"_s, u"activewindow"_s}); activeDoc.has_value() && activeDoc->isObject()) {
            const QJsonObject obj = activeDoc->object();
            const QString address = obj.value(u"address"_s).toString();
            const QString winClass = obj.value(u"class"_s).toString();
            const QJsonArray atArr = obj.value(u"at"_s).toArray();
            const QJsonArray sizeArr = obj.value(u"size"_s).toArray();
            if (!address.isEmpty() && winClass != u"org.kde.spectacle"_s && atArr.size() >= 2 && sizeArr.size() >= 2) {
                winRect = QRectF(atArr.at(0).toDouble(), atArr.at(1).toDouble(), sizeArr.at(0).toDouble(), sizeArr.at(1).toDouble());
                winMonitorId = obj.value(u"monitor"_s).toInt(-1);
                windowTitle = obj.value(u"title"_s).toString();
            }
        }

        if (winRect.isEmpty()) {
            const auto clientsDoc = runSyncHyprctlJson({u"-j"_s, u"clients"_s}, &queryErr);
            if (!clientsDoc.has_value() || !clientsDoc->isArray()) {
                Q_EMIT recordingFailed(queryErr.isEmpty() ? i18n("Failed to query Hyprland windows.") : queryErr);
                return;
            }
            const HyprMonitor focusedMonitor = [&monitors]() {
                for (const HyprMonitor &m : monitors) {
                    if (m.focused) {
                        return m;
                    }
                }
                return monitors.constFirst();
            }();
            int bestFocusHistory = std::numeric_limits<int>::max();
            for (const QJsonValue &val : clientsDoc->array()) {
                if (!val.isObject()) {
                    continue;
                }
                const QJsonObject obj = val.toObject();
                if (!obj.value(u"mapped"_s).toBool(false) || obj.value(u"hidden"_s).toBool(false)) {
                    continue;
                }
                if (obj.value(u"class"_s).toString() == u"org.kde.spectacle"_s) {
                    continue;
                }
                const int wsId = obj.value(u"workspace"_s).toObject().value(u"id"_s).toInt(-1);
                if (focusedMonitor.activeWorkspaceId != -1 && wsId != focusedMonitor.activeWorkspaceId) {
                    continue;
                }
                const QJsonArray atArr = obj.value(u"at"_s).toArray();
                const QJsonArray sizeArr = obj.value(u"size"_s).toArray();
                if (atArr.size() < 2 || sizeArr.size() < 2) {
                    continue;
                }
                const QRectF candRect(atArr.at(0).toDouble(), atArr.at(1).toDouble(), sizeArr.at(0).toDouble(), sizeArr.at(1).toDouble());
                const int fh = obj.value(u"focusHistoryID"_s).toInt(std::numeric_limits<int>::max());
                if (!candRect.isEmpty() && fh < bestFocusHistory) {
                    bestFocusHistory = fh;
                    winRect = candRect;
                    winMonitorId = obj.value(u"monitor"_s).toInt(-1);
                    windowTitle = obj.value(u"title"_s).toString();
                }
            }
        }

        if (winRect.isEmpty()) {
            Q_EMIT recordingFailed(i18n("No window found to record."));
            return;
        }

        HyprMonitor targetMonitor;
        bool foundMonitor = false;
        for (const HyprMonitor &m : monitors) {
            if (m.id == winMonitorId) {
                targetMonitor = m;
                foundMonitor = true;
                break;
            }
        }
        if (!foundMonitor) {
            targetMonitor = monitorForPoint(monitors, winRect.center());
        }

        const QRectF clamped = winRect.intersected(targetMonitor.logicalRect);
        if (clamped.isEmpty()) {
            Q_EMIT recordingFailed(i18n("Target window is outside visible monitor bounds."));
            return;
        }
        targetArgs = {u"-g"_s, formatEvenGeometry(clamped)};
        break;
    }
    default:
        Q_EMIT recordingFailed(i18n("Unsupported recording mode."));
        return;
    }

    Format format = static_cast<Format>(Settings::preferredVideoFormat());
    if (!supportedFormats().testFlag(format)) {
        format = Format::MP4_H264;
        Settings::setPreferredVideoFormat(format);
    }

    QString outputPath;
    if (!fileUrl.isValid()) {
        ExportManager::instance()->updateTimestamp();
        const QString filename = ExportManager::formattedFilename(Settings::videoFilenameTemplate(),
                                                                  ExportManager::instance()->timestamp(),
                                                                  windowTitle,
                                                                  Settings::videoSaveLocation());
        const QUrl tempUrl = ExportManager::instance()->tempVideoUrl(filename);
        if (!tempUrl.isLocalFile()) {
            Q_EMIT recordingFailed(
                i18nc("@info:shell, %1 is the temporary URL", "Failed to record: Temporary file URL is not a local file (%1)", tempUrl.toString()));
            return;
        }
        if (!mkDirPath(tempUrl)) {
            const QString dirPath = tempUrl.adjusted(QUrl::RemoveFilename).toLocalFile();
            Q_EMIT recordingFailed(i18nc("@info:shell, %1 is a directory path", "Failed to record: Unable to create folder (%1)", dirPath));
            return;
        }
        outputPath = tempUrl.toLocalFile();
    } else {
        if (!fileUrl.isLocalFile()) {
            Q_EMIT recordingFailed(
                i18nc("@info:shell, %1 is the output file URL", "Failed to record: Output file URL is not a local file (%1)", fileUrl.toString()));
            return;
        }
        if (!mkDirPath(fileUrl)) {
            const QString dirPath = fileUrl.adjusted(QUrl::RemoveFilename).toLocalFile();
            Q_EMIT recordingFailed(i18nc("@info:shell, %1 is a directory path", "Failed to record: Unable to create folder (%1)", dirPath));
            return;
        }
        outputPath = fileUrl.toLocalFile();
        const Format pathFormat = formatForPath(outputPath);
        if (pathFormat != Format::NoFormat && supportedFormats().testFlag(pathFormat)) {
            format = pathFormat;
        }
    }

    m_startDelayTimer = new QTimer(this);
    m_startDelayTimer->setSingleShot(true);
    m_startDelayTimer->setInterval(150);
    QTimer *delayTimer = m_startDelayTimer;
    connect(delayTimer, &QTimer::timeout, this, [this, delayTimer, recordingMode, format, outputPath, targetArgs]() {
        if (m_startDelayTimer == delayTimer) {
            m_startDelayTimer.clear();
        }
        delayTimer->deleteLater();
        launchRecorder(recordingMode, format, outputPath, targetArgs);
    });
    m_startDelayTimer->start();
}

void VideoPlatformHyprland::launchRecorder(RecordingMode recordingMode, Format format, const QString &outputPath, const QStringList &targetArgs)
{
    const QString wfRecorder = QStandardPaths::findExecutable(u"wf-recorder"_s);
    if (wfRecorder.isEmpty()) {
        Q_EMIT recordingFailed(i18n("wf-recorder executable not found."));
        return;
    }

    m_outputPath = outputPath;
    m_activeFormat = format;
    m_tempCapturePath.clear();
    m_stderrBuffer.clear();

    const bool needsTranscode = (format == Format::WebP || format == Format::Gif);
    const QString capturePath = needsTranscode ? (outputPath + u".tmp-capture.mp4"_s) : outputPath;
    if (needsTranscode) {
        m_tempCapturePath = capturePath;
    }

    const QString audioSource = formatSupportsAudio(format) ? resolveAudioSource() : QString();
    m_recordingAudio = !audioSource.isEmpty();

    QStringList args{u"-y"_s};
    switch (format) {
    case Format::WebM_VP9:
        args << u"-c"_s << u"libvpx-vp9"_s << u"-x"_s << u"yuv420p"_s << u"-p"_s << u"deadline=realtime"_s << u"-p"_s << u"cpu-used=6"_s;
        break;
    case Format::MP4_H264:
    case Format::WebP:
    case Format::Gif:
    default:
        args << u"-c"_s << u"libx264"_s << u"-x"_s << u"yuv420p"_s << u"-p"_s << u"preset=veryfast"_s;
        break;
    }
    args << targetArgs;
    if (!audioSource.isEmpty()) {
        args << (u"--audio="_s + audioSource);
        if (format == Format::WebM_VP9) {
            args << u"-C"_s << u"libopus"_s;
        }
    }
    args << u"-f"_s << capturePath;

    m_process = new QProcess(this);
    QProcess *process = m_process;

    connect(process, &QProcess::readyReadStandardError, this, [this, process]() {
        if (m_process != process) {
            return;
        }
        m_stderrBuffer.append(QString::fromLocal8Bit(process->readAllStandardError()));
    });

    connect(process, &QProcess::started, this, [this, process, recordingMode]() {
        if (m_process != process) {
            return;
        }
        setRecordingMode(recordingMode);
        setRecordingState(RecordingState::Recording);
    });

    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (m_process != process) {
            return;
        }
        if (error == QProcess::FailedToStart || process->state() == QProcess::NotRunning) {
            m_stderrBuffer.append(QString::fromLocal8Bit(process->readAllStandardError()));
            const QString msg = m_stderrBuffer.trimmed().isEmpty() ? process->errorString() : m_stderrBuffer.trimmed();
            cleanupRecorder();
            setRecordingState(RecordingState::NotRecording);
            Q_EMIT recordingFailed(i18n("Failed to run wf-recorder: %1", msg));
        }
    });

    connect(process, &QProcess::finished, this, [this, process, needsTranscode, format, capturePath](int exitCode, QProcess::ExitStatus exitStatus) {
        if (m_process != process) {
            return;
        }
        m_stderrBuffer.append(QString::fromLocal8Bit(process->readAllStandardError()));
        const QString savedPath = m_outputPath;
        const QString stderrSummary = m_stderrBuffer.trimmed();

        if (m_killTimer) {
            m_killTimer->stop();
            m_killTimer->deleteLater();
            m_killTimer.clear();
        }
        m_process->disconnect();
        m_process->deleteLater();
        m_process.clear();
        m_recordingAudio = false;

        const QFileInfo info(capturePath);
        if (exitStatus == QProcess::NormalExit && exitCode == 0 && info.exists() && info.size() > 0) {
            if (needsTranscode) {
                startTranscode(format, capturePath, savedPath);
            } else {
                setRecordingState(RecordingState::Finished);
                Q_EMIT recordingSaved(QUrl::fromLocalFile(savedPath));
            }
        } else {
            if (!m_tempCapturePath.isEmpty()) {
                QFile::remove(m_tempCapturePath);
                m_tempCapturePath.clear();
            }
            setRecordingState(RecordingState::NotRecording);
            const QString details = stderrSummary.isEmpty() ? i18n("Output file was not created.") : stderrSummary;
            Q_EMIT recordingFailed(i18n("wf-recorder failed (exit code %1): %2", exitCode, details));
        }
    });

    qDebug() << "VideoPlatformHyprland: Starting wf-recorder" << args;
    process->start(wfRecorder, args);
}

void VideoPlatformHyprland::startTranscode(Format format, const QString &inputPath, const QString &outputPath)
{
    const QString ffmpeg = QStandardPaths::findExecutable(u"ffmpeg"_s);
    if (ffmpeg.isEmpty()) {
        QFile::remove(inputPath);
        m_tempCapturePath.clear();
        setRecordingState(RecordingState::NotRecording);
        Q_EMIT recordingFailed(i18n("ffmpeg executable not found for %1 conversion.", extensionForFormat(format)));
        return;
    }

    setRecordingState(RecordingState::Rendering);
    m_stderrBuffer.clear();

    QStringList args{u"-y"_s, u"-i"_s, inputPath};
    if (format == Format::WebP) {
        args << u"-vcodec"_s << u"libwebp_anim"_s << u"-loop"_s << u"0"_s << u"-preset"_s << u"default"_s << u"-an"_s << u"-vsync"_s << u"0"_s << outputPath;
    } else {
        args << u"-vf"_s << u"fps=15,split[s0][s1];[s0]palettegen[p];[s1][p]paletteuse"_s << u"-loop"_s << u"0"_s << outputPath;
    }

    m_transcodeProcess = new QProcess(this);
    QProcess *proc = m_transcodeProcess;

    connect(proc, &QProcess::readyReadStandardError, this, [this, proc]() {
        if (m_transcodeProcess != proc) {
            return;
        }
        m_stderrBuffer.append(QString::fromLocal8Bit(proc->readAllStandardError()));
    });

    connect(proc, &QProcess::errorOccurred, this, [this, proc, inputPath](QProcess::ProcessError error) {
        if (m_transcodeProcess != proc) {
            return;
        }
        if (error == QProcess::FailedToStart || proc->state() == QProcess::NotRunning) {
            const QString msg = m_stderrBuffer.trimmed().isEmpty() ? proc->errorString() : m_stderrBuffer.trimmed();
            QFile::remove(inputPath);
            m_tempCapturePath.clear();
            cleanupRecorder();
            setRecordingState(RecordingState::NotRecording);
            Q_EMIT recordingFailed(i18n("Failed to run ffmpeg: %1", msg));
        }
    });

    connect(proc, &QProcess::finished, this, [this, proc, inputPath, outputPath](int exitCode, QProcess::ExitStatus exitStatus) {
        if (m_transcodeProcess != proc) {
            return;
        }
        m_stderrBuffer.append(QString::fromLocal8Bit(proc->readAllStandardError()));
        const QString stderrSummary = m_stderrBuffer.trimmed();
        QFile::remove(inputPath);
        m_tempCapturePath.clear();
        cleanupRecorder();

        const QFileInfo info(outputPath);
        if (exitStatus == QProcess::NormalExit && exitCode == 0 && info.exists() && info.size() > 0) {
            setRecordingState(RecordingState::Finished);
            Q_EMIT recordingSaved(QUrl::fromLocalFile(outputPath));
        } else {
            setRecordingState(RecordingState::NotRecording);
            const QString details = stderrSummary.isEmpty() ? i18n("Converted output file was not created.") : stderrSummary;
            Q_EMIT recordingFailed(i18n("ffmpeg conversion failed (exit code %1): %2", exitCode, details));
        }
    });

    qDebug() << "VideoPlatformHyprland: Starting ffmpeg transcode" << args;
    proc->start(ffmpeg, args);
}

void VideoPlatformHyprland::finishRecording()
{
    if (m_startDelayTimer) {
        m_startDelayTimer->stop();
        m_startDelayTimer->deleteLater();
        m_startDelayTimer.clear();
        m_recordingAudio = false;
        setRecordingState(RecordingState::NotRecording);
        Q_EMIT recordingCanceled(i18n("Recording canceled."));
        return;
    }

    if (m_transcodeProcess && m_transcodeProcess->state() != QProcess::NotRunning) {
        m_transcodeProcess->kill();
        return;
    }

    if (!m_process || m_process->state() == QProcess::NotRunning) {
        return;
    }

    if (recordingState() == RecordingState::Rendering) {
        m_process->kill();
        return;
    }

    setRecordingState(RecordingState::Rendering);

    const qint64 pid = m_process->processId();
    if (pid > 0) {
        ::kill(static_cast<pid_t>(pid), SIGINT);
    } else {
        m_process->terminate();
    }

    m_killTimer = new QTimer(this);
    m_killTimer->setSingleShot(true);
    m_killTimer->setInterval(5000);
    QTimer *killTimer = m_killTimer;
    QProcess *process = m_process;
    connect(killTimer, &QTimer::timeout, this, [this, killTimer, process]() {
        if (m_killTimer == killTimer) {
            m_killTimer.clear();
        }
        killTimer->deleteLater();
        if (m_process == process && process->state() != QProcess::NotRunning) {
            qWarning() << "VideoPlatformHyprland: wf-recorder did not exit after SIGINT; killing";
            process->kill();
        }
    });
    m_killTimer->start();
}

void VideoPlatformHyprland::cleanupRecorder()
{
    if (m_killTimer) {
        m_killTimer->stop();
        m_killTimer->deleteLater();
        m_killTimer.clear();
    }
    if (m_process) {
        m_process->disconnect();
        m_process->deleteLater();
        m_process.clear();
    }
    if (m_transcodeProcess) {
        m_transcodeProcess->disconnect();
        m_transcodeProcess->deleteLater();
        m_transcodeProcess.clear();
    }
    if (!m_tempCapturePath.isEmpty()) {
        QFile::remove(m_tempCapturePath);
        m_tempCapturePath.clear();
    }
    m_recordingAudio = false;
}

#include "moc_VideoPlatformHyprland.cpp"
