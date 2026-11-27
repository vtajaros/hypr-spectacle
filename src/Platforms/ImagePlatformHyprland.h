/*
    SPDX-FileCopyrightText: 2026 Spectacle Contributors

    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#pragma once

#include "ImagePlatform.h"

#include <QList>
#include <QPointer>
#include <QRectF>
#include <QString>

#include <optional>

/**
 * The ImagePlatformHyprland class uses hyprctl and grim to capture screenshots
 * on the Hyprland Wayland compositor.
 */
class ImagePlatformHyprland final : public ImagePlatform
{
    Q_OBJECT

public:
    explicit ImagePlatformHyprland(QObject *parent = nullptr);
    ~ImagePlatformHyprland() override;

    GrabModes supportedGrabModes() const override;
    ShutterModes supportedShutterModes() const override;

    static bool isAvailable();

public Q_SLOTS:
    void
    doGrab(ImagePlatform::ShutterMode shutterMode, ImagePlatform::GrabMode grabMode, bool includePointer, bool includeDecorations, bool includeShadow) override;

private:
    struct MonitorInfo {
        QString name;
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
        double scale = 1.0;
        int transform = 0;
        bool focused = false;

        QRectF logicalRect() const;
    };

    struct MonitorCapture {
        MonitorInfo monitor;
        QImage image;
    };

    class ActiveGrab;

    static std::optional<QList<MonitorInfo>> parseMonitorsJson(const QByteArray &jsonData, QString *errorMessage = nullptr);
    static QImage composeImages(const QList<MonitorCapture> &captures);

    void startMonitorQuery(GrabMode grabMode, bool includePointer);
    void startMonitorCaptures(const QList<MonitorInfo> &monitors);
    void finishGrabSuccess(const QImage &image);
    void finishGrabFailure(const QString &message);
    void abortActiveGrab();

    QPointer<ActiveGrab> m_activeGrab;
};
