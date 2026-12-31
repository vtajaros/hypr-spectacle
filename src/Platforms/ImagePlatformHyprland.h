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

#include <functional>
#include <optional>

class QJsonDocument;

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
        int id = -1;
        QString name;
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
        double scale = 1.0;
        int transform = 0;
        int activeWorkspaceId = -1;
        bool focused = false;

        QRectF logicalRect() const;
    };

    struct MonitorCapture {
        MonitorInfo monitor;
        QImage image;
    };

    class ActiveGrab;

    static std::optional<QList<MonitorInfo>> parseMonitorsJson(const QByteArray &jsonData, QString *errorMessage = nullptr);
    static const MonitorInfo &monitorForPoint(const QList<MonitorInfo> &monitors, const QPointF &point);
    static QImage composeImages(const QList<MonitorCapture> &captures);
    static QImage scaleCompositeToLogical(const QImage &image);

    void runHyprctlJson(ActiveGrab *grab, const QStringList &args, std::function<void(const QJsonDocument &)> onSuccess);
    void startMonitorQuery(GrabMode grabMode, bool includePointer);
    void handleMonitorsReady(const QList<MonitorInfo> &monitors);
    void startMonitorCaptures(const QList<MonitorInfo> &monitors);
    void startGeometryCapture(const QRectF &logicalRect, double scale, const QString &screenName, const QString &windowTitle);
    void finishGrabSuccess(const QImage &image);
    void finishGrabFailure(const QString &message);
    void abortActiveGrab();
    void updateSupportedGrabModes();

    GrabModes m_grabModes;
    QPointer<ActiveGrab> m_activeGrab;
};
