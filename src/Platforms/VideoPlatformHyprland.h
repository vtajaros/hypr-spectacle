/*
    SPDX-FileCopyrightText: 2026 Spectacle Contributors

    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include "VideoPlatform.h"

#include <QPointer>
#include <QString>
#include <QStringList>

class QProcess;
class QTimer;

/**
 * The VideoPlatformHyprland class uses wf-recorder and hyprctl to record
 * screens, windows, and regions on the Hyprland Wayland compositor.
 */
class VideoPlatformHyprland final : public VideoPlatform
{
    Q_OBJECT

public:
    explicit VideoPlatformHyprland(QObject *parent = nullptr);
    ~VideoPlatformHyprland() override;

    RecordingModes supportedRecordingModes() const override;
    Formats supportedFormats() const override;
    bool isRecordingAudio() const override;

    static bool isAvailable();

public Q_SLOTS:
    void startRecording(const QUrl &fileUrl,
                        VideoPlatform::RecordingMode recordingMode,
                        const QVariantMap &options,
                        bool includePointer) override;
    void finishRecording() override;

private:
    static QString resolveAudioSource();
    static bool mkDirPath(const QUrl &fileUrl);
    void syncAudioOptionsFromCheckboxes();
    void launchRecorder(RecordingMode recordingMode, Format format, const QString &outputPath, const QStringList &targetArgs);
    void startTranscode(Format format, const QString &inputPath, const QString &outputPath);
    void cleanupRecorder();

    QPointer<QProcess> m_process;
    QPointer<QProcess> m_transcodeProcess;
    QPointer<QTimer> m_startDelayTimer;
    QPointer<QTimer> m_killTimer;
    QString m_outputPath;
    QString m_tempCapturePath;
    QString m_stderrBuffer;
    Format m_activeFormat = Format::MP4_H264;
    bool m_recordingAudio = false;
    bool m_syncingAudioSettings = false;
};
