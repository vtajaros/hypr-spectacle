/*
    SPDX-FileCopyrightText: 2026 Spectacle Contributors

    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "ImagePlatformHyprland.h"
#include "ImageMetaData.h"

#include <KLocalizedString>

#include <QColorSpace>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QPainter>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

using namespace Qt::StringLiterals;

static constexpr int s_processTimeoutMs = 10000;

class ImagePlatformHyprland::ActiveGrab final : public QObject
{
public:
    explicit ActiveGrab(GrabMode mode, bool pointer, QObject *parent = nullptr)
        : QObject(parent)
        , grabMode(mode)
        , includePointer(pointer)
    {
    }

    ~ActiveGrab() override
    {
        cancelAll();
    }

    void cancelAll()
    {
        for (const QPointer<QTimer> &timer : std::as_const(timers)) {
            if (timer) {
                timer->stop();
                timer->disconnect();
            }
        }
        timers.clear();

        for (const QPointer<QProcess> &process : std::as_const(processes)) {
            if (process) {
                process->disconnect();
                if (process->state() != QProcess::NotRunning) {
                    process->kill();
                }
            }
        }
        processes.clear();
    }

    GrabMode grabMode = GrabMode::NoGrabModes;
    bool includePointer = false;
    QList<QPointer<QProcess>> processes;
    QList<QPointer<QTimer>> timers;
    int totalMonitors = 0;
    int finishedMonitors = 0;
    QList<MonitorCapture> captures;
    QStringList errors;
};

QRectF ImagePlatformHyprland::MonitorInfo::logicalRect() const
{
    const double effectiveScale = (std::isfinite(scale) && scale > 0.0) ? scale : 1.0;
    if (transform % 2 != 0) {
        return QRectF(x, y, height / effectiveScale, width / effectiveScale);
    }
    return QRectF(x, y, width / effectiveScale, height / effectiveScale);
}

ImagePlatformHyprland::ImagePlatformHyprland(QObject *parent)
    : ImagePlatform(parent)
{
}

ImagePlatformHyprland::~ImagePlatformHyprland()
{
    abortActiveGrab();
}

ImagePlatform::GrabModes ImagePlatformHyprland::supportedGrabModes() const
{
    return GrabMode::AllScreens | GrabMode::PerScreenImageNative;
}

ImagePlatform::ShutterModes ImagePlatformHyprland::supportedShutterModes() const
{
    return ShutterMode::Immediate;
}

bool ImagePlatformHyprland::isAvailable()
{
    static const bool available = []() {
        if (qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE")) {
            return false;
        }
        const QString grimPath = QStandardPaths::findExecutable(u"grim"_s);
        const QString hyprctlPath = QStandardPaths::findExecutable(u"hyprctl"_s);
        if (grimPath.isEmpty() || hyprctlPath.isEmpty()) {
            qWarning() << "ImagePlatformHyprland: HYPRLAND_INSTANCE_SIGNATURE is set, but required executables are missing"
                       << "(grim:" << grimPath << ", hyprctl:" << hyprctlPath << ")";
            return false;
        }
        qDebug() << "ImagePlatformHyprland: Backend available using hyprctl:" << hyprctlPath << "and grim:" << grimPath;
        return true;
    }();
    return available;
}

void ImagePlatformHyprland::doGrab(ShutterMode shutterMode, GrabMode grabMode, bool includePointer, bool includeDecorations, bool includeShadow)
{
    Q_UNUSED(shutterMode)
    Q_UNUSED(includeDecorations)
    Q_UNUSED(includeShadow)

    if (m_activeGrab) {
        qWarning() << "ImagePlatformHyprland: Rejecting doGrab because another capture is already in progress";
        Q_EMIT newScreenshotFailed(i18n("A screenshot capture is already in progress."));
        return;
    }

    if (grabMode != GrabMode::AllScreens && grabMode != GrabMode::PerScreenImageNative) {
        qWarning() << "ImagePlatformHyprland: Unsupported grab mode requested:" << grabMode;
        Q_EMIT newScreenshotFailed(i18n("Capture mode not supported by the Hyprland backend yet"));
        return;
    }

    startMonitorQuery(grabMode, includePointer);
}

std::optional<QList<ImagePlatformHyprland::MonitorInfo>> ImagePlatformHyprland::parseMonitorsJson(const QByteArray &jsonData, QString *errorMessage)
{
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(jsonData, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isArray()) {
        const QString msg = parseError.error != QJsonParseError::NoError
            ? i18n("Failed to parse hyprctl monitors JSON: %1", parseError.errorString())
            : i18n("Unexpected hyprctl monitors JSON format: expected an array");
        if (errorMessage) {
            *errorMessage = msg;
        }
        return std::nullopt;
    }

    QList<MonitorInfo> monitors;
    const QJsonArray array = doc.array();
    monitors.reserve(array.size());

    for (const QJsonValue &value : array) {
        if (!value.isObject()) {
            continue;
        }
        const QJsonObject obj = value.toObject();
        if (obj.value(u"disabled"_s).toBool(false)) {
            continue;
        }

        MonitorInfo monitor;
        monitor.name = obj.value(u"name"_s).toString();
        monitor.x = obj.value(u"x"_s).toInt();
        monitor.y = obj.value(u"y"_s).toInt();
        monitor.width = obj.value(u"width"_s).toInt();
        monitor.height = obj.value(u"height"_s).toInt();
        monitor.scale = obj.value(u"scale"_s).toDouble(1.0);
        monitor.transform = obj.value(u"transform"_s).toInt(0);
        monitor.focused = obj.value(u"focused"_s).toBool(false);

        if (monitor.name.isEmpty() || monitor.width <= 0 || monitor.height <= 0) {
            qWarning() << "ImagePlatformHyprland: Skipping monitor with invalid geometry or name:" << obj;
            continue;
        }

        if (!std::isfinite(monitor.scale) || monitor.scale <= 0.0) {
            qWarning() << "ImagePlatformHyprland: Monitor" << monitor.name << "reported invalid scale" << monitor.scale << "; defaulting to 1.0";
            monitor.scale = 1.0;
        }

        if (monitor.transform % 2 != 0) {
            qWarning() << "ImagePlatformHyprland: Monitor" << monitor.name << "has odd transform" << monitor.transform
                       << "(rotated 90/270); rotation handling is untested";
        }

        monitors.append(monitor);
    }

    if (monitors.isEmpty()) {
        if (errorMessage) {
            *errorMessage = i18n("No enabled monitors were reported by hyprctl.");
        }
        return std::nullopt;
    }

    return monitors;
}

QImage ImagePlatformHyprland::composeImages(const QList<MonitorCapture> &captures)
{
    if (captures.isEmpty()) {
        return {};
    }
    if (captures.size() == 1) {
        return captures.constFirst().image;
    }

    QRectF imageRect;
    qreal maxDpr = 0;
    ImageMetaData::SubGeometryList geometryList;
    for (const auto &capture : captures) {
        const qreal dpr = capture.image.devicePixelRatio();
        const QRectF rect = capture.monitor.logicalRect();
        maxDpr = std::max(maxDpr, dpr);
        imageRect |= rect;
        geometryList << ImageMetaData::subGeometryPropertyMap(rect, dpr);
    }

    if (maxDpr <= 0 || imageRect.isEmpty()) {
        return {};
    }

    const QPointF origin = imageRect.topLeft();
    static constexpr auto finalFormat = QImage::Format_RGBA8888_Premultiplied;
    const bool allSameDpr = std::all_of(captures.cbegin(), captures.cend(), [maxDpr](const MonitorCapture &capture) {
        return capture.image.devicePixelRatio() == maxDpr;
    });

    if (allSameDpr) {
        QImage finalImage{(imageRect.size() * maxDpr).toSize(), finalFormat};
        finalImage.setColorSpace(QColorSpace::SRgb);
        finalImage.fill(QColorConstants::Transparent);
        QPainter painter(&finalImage);
        for (const auto &capture : captures) {
            painter.drawImage(QRectF{(capture.monitor.logicalRect().topLeft() - origin) * maxDpr, capture.image.size()}, capture.image);
        }
        painter.end();
        // Set DPR after painting so it does not affect QPainter target coordinates.
        finalImage.setDevicePixelRatio(maxDpr);
        ImageMetaData::setLogicalXY(finalImage, origin.x(), origin.y());
        ImageMetaData::setSubGeometryList(finalImage, geometryList);
        return finalImage;
    }

    // Ceil to the next integer DPR so integer-DPR monitors remain crisp.
    const qreal finalDpr = std::ceil(maxDpr);
    QImage finalImage{(imageRect.size() * finalDpr).toSize(), finalFormat};
    finalImage.setColorSpace(QColorSpace::SRgb);
    finalImage.fill(Qt::transparent);
    QPainter painter(&finalImage);
    for (const auto &capture : captures) {
        const QRectF rect = capture.monitor.logicalRect();
        const QPointF pos = (rect.topLeft() - origin) * finalDpr;
        const QSize size = (rect.size() * finalDpr).toSize();
        const qreal imageDpr = capture.image.devicePixelRatio();
        const bool hasIntDpr = static_cast<int>(imageDpr) == imageDpr;
        painter.setRenderHint(QPainter::SmoothPixmapTransform, !hasIntDpr);
        painter.drawImage(QRectF{pos, size}, capture.image);
    }
    painter.end();
    finalImage.setDevicePixelRatio(finalDpr);
    ImageMetaData::setLogicalXY(finalImage, origin.x(), origin.y());
    ImageMetaData::setSubGeometryList(finalImage, geometryList);
    return finalImage;
}

void ImagePlatformHyprland::startMonitorQuery(GrabMode grabMode, bool includePointer)
{
    m_activeGrab = new ActiveGrab(grabMode, includePointer, this);
    ActiveGrab *grab = m_activeGrab;

    auto *process = new QProcess(grab);
    auto *timer = new QTimer(grab);
    grab->processes.append(process);
    grab->timers.append(timer);

    timer->setSingleShot(true);
    timer->setInterval(s_processTimeoutMs);

    struct QueryState {
        QByteArray stdoutData;
        QByteArray stderrData;
        bool completed = false;
    };
    auto state = std::make_shared<QueryState>();

    connect(process, &QProcess::readyReadStandardOutput, grab, [process, state]() {
        state->stdoutData.append(process->readAllStandardOutput());
    });
    connect(process, &QProcess::readyReadStandardError, grab, [process, state]() {
        state->stderrData.append(process->readAllStandardError());
    });

    connect(timer, &QTimer::timeout, this, [this, grab, process, state]() {
        if (state->completed || m_activeGrab != grab) {
            return;
        }
        state->completed = true;
        process->disconnect(grab);
        process->disconnect();
        if (process->state() != QProcess::NotRunning) {
            process->kill();
        }
        qWarning() << "ImagePlatformHyprland: hyprctl -j monitors timed out after" << s_processTimeoutMs << "ms";
        finishGrabFailure(i18n("Timed out while querying Hyprland monitors with hyprctl."));
    });

    connect(process, &QProcess::errorOccurred, this, [this, grab, process, timer, state](QProcess::ProcessError error) {
        if (state->completed || m_activeGrab != grab) {
            return;
        }
        if (error == QProcess::FailedToStart || process->state() == QProcess::NotRunning) {
            state->completed = true;
            timer->stop();
            state->stderrData.append(process->readAllStandardError());
            const QString details = QString::fromLocal8Bit(state->stderrData).trimmed();
            const QString errorMsg = details.isEmpty() ? process->errorString() : details;
            qWarning() << "ImagePlatformHyprland: hyprctl process error:" << error << errorMsg;
            finishGrabFailure(i18n("Failed to run hyprctl: %1", errorMsg));
        }
    });

    connect(process, &QProcess::finished, this, [this, grab, process, timer, state](int exitCode, QProcess::ExitStatus exitStatus) {
        if (state->completed || m_activeGrab != grab) {
            return;
        }
        state->completed = true;
        timer->stop();
        state->stdoutData.append(process->readAllStandardOutput());
        state->stderrData.append(process->readAllStandardError());

        if (exitStatus != QProcess::NormalExit || exitCode != 0) {
            const QString stderrText = QString::fromLocal8Bit(state->stderrData).trimmed();
            qWarning() << "ImagePlatformHyprland: hyprctl -j monitors failed with exit code" << exitCode << "stderr:" << stderrText;
            finishGrabFailure(i18n("hyprctl failed (exit code %1): %2", exitCode, stderrText));
            return;
        }

        QString parseError;
        const auto monitors = parseMonitorsJson(state->stdoutData, &parseError);
        if (!monitors.has_value()) {
            qWarning() << "ImagePlatformHyprland:" << parseError;
            finishGrabFailure(parseError);
            return;
        }

        startMonitorCaptures(monitors.value());
    });

    qDebug() << "ImagePlatformHyprland: Querying monitors via hyprctl -j monitors";
    timer->start();
    process->start(u"hyprctl"_s, {u"-j"_s, u"monitors"_s});
}

void ImagePlatformHyprland::startMonitorCaptures(const QList<MonitorInfo> &monitors)
{
    ActiveGrab *grab = m_activeGrab;
    if (!grab) {
        return;
    }

    grab->totalMonitors = monitors.size();
    grab->finishedMonitors = 0;
    grab->captures.reserve(monitors.size());

    for (const MonitorInfo &monitor : monitors) {
        auto *process = new QProcess(grab);
        auto *timer = new QTimer(grab);
        grab->processes.append(process);
        grab->timers.append(timer);

        timer->setSingleShot(true);
        timer->setInterval(s_processTimeoutMs);

        struct CaptureState {
            QByteArray stdoutData;
            QByteArray stderrData;
            bool completed = false;
        };
        auto state = std::make_shared<CaptureState>();

        auto completeMonitor = [this, grab, monitor](const QImage &image, const QString &errorMsg) {
            if (m_activeGrab != grab) {
                return;
            }
            if (!errorMsg.isEmpty()) {
                grab->errors.append(errorMsg);
            } else {
                grab->captures.append(MonitorCapture{monitor, image});
            }

            ++grab->finishedMonitors;
            if (grab->finishedMonitors < grab->totalMonitors) {
                return;
            }

            if (!grab->errors.isEmpty()) {
                finishGrabFailure(grab->errors.join(u'\n'));
                return;
            }

            const QImage finalImage = composeImages(grab->captures);
            if (finalImage.isNull()) {
                qWarning() << "ImagePlatformHyprland: Failed to compose captured monitor images";
                finishGrabFailure(i18n("Failed to compose screenshot from captured monitors."));
                return;
            }

            finishGrabSuccess(finalImage);
        };

        connect(process, &QProcess::readyReadStandardOutput, grab, [process, state]() {
            state->stdoutData.append(process->readAllStandardOutput());
        });
        connect(process, &QProcess::readyReadStandardError, grab, [process, state]() {
            state->stderrData.append(process->readAllStandardError());
        });

        connect(timer, &QTimer::timeout, this, [this, grab, process, monitor, state, completeMonitor]() {
            if (state->completed || m_activeGrab != grab) {
                return;
            }
            state->completed = true;
            process->disconnect(grab);
            process->disconnect();
            if (process->state() != QProcess::NotRunning) {
                process->kill();
            }
            state->stderrData.append(process->readAllStandardError());
            const QString stderrText = QString::fromLocal8Bit(state->stderrData).trimmed();
            qWarning() << "ImagePlatformHyprland: grim timed out for monitor" << monitor.name << "stderr:" << stderrText;
            completeMonitor({}, i18n("grim timed out capturing monitor %1%2", monitor.name, stderrText.isEmpty() ? QString() : u": "_s + stderrText));
        });

        connect(process, &QProcess::errorOccurred, this, [this, grab, process, timer, monitor, state, completeMonitor](QProcess::ProcessError error) {
            if (state->completed || m_activeGrab != grab) {
                return;
            }
            if (error == QProcess::FailedToStart || process->state() == QProcess::NotRunning) {
                state->completed = true;
                timer->stop();
                state->stderrData.append(process->readAllStandardError());
                const QString stderrText = QString::fromLocal8Bit(state->stderrData).trimmed();
                const QString details = stderrText.isEmpty() ? process->errorString() : stderrText;
                qWarning() << "ImagePlatformHyprland: grim failed to run for monitor" << monitor.name << ":" << details;
                completeMonitor({}, i18n("Failed to capture monitor %1 with grim: %2", monitor.name, details));
            }
        });

        connect(process, &QProcess::finished, this, [this, grab, process, timer, monitor, state, completeMonitor](int exitCode, QProcess::ExitStatus exitStatus) {
            if (state->completed || m_activeGrab != grab) {
                return;
            }
            state->completed = true;
            timer->stop();
            state->stdoutData.append(process->readAllStandardOutput());
            state->stderrData.append(process->readAllStandardError());
            const QString stderrText = QString::fromLocal8Bit(state->stderrData).trimmed();

            if (exitStatus != QProcess::NormalExit || exitCode != 0) {
                qWarning() << "ImagePlatformHyprland: grim failed for monitor" << monitor.name << "with exit code" << exitCode << "stderr:" << stderrText;
                completeMonitor({}, i18n("grim failed for monitor %1 (exit code %2): %3", monitor.name, exitCode, stderrText));
                return;
            }

            if (state->stdoutData.isEmpty()) {
                qWarning() << "ImagePlatformHyprland: grim produced empty output for monitor" << monitor.name << "stderr:" << stderrText;
                completeMonitor({}, i18n("grim produced empty output for monitor %1%2", monitor.name, stderrText.isEmpty() ? QString() : u": "_s + stderrText));
                return;
            }

            QImage image;
            if (!image.loadFromData(state->stdoutData, "PPM") || image.isNull()) {
                qWarning() << "ImagePlatformHyprland: Failed to decode PPM image for monitor" << monitor.name << "stderr:" << stderrText;
                completeMonitor({},
                                i18n("Failed to decode grim PPM output for monitor %1%2",
                                     monitor.name,
                                     stderrText.isEmpty() ? QString() : u": "_s + stderrText));
                return;
            }

            image.setColorSpace(QColorSpace::SRgb);
            image.setDevicePixelRatio(monitor.scale);
            ImageMetaData::setScreen(image, monitor.name);
            ImageMetaData::setLogicalXY(image, monitor.x, monitor.y);

            qDebug() << "ImagePlatformHyprland: Captured monitor" << monitor.name << "pixelSize:" << image.size() << "dpr:" << image.devicePixelRatio()
                     << "logicalRect:" << monitor.logicalRect();
            completeMonitor(image, {});
        });

        QStringList args{
            u"-o"_s,
            monitor.name,
            u"-s"_s,
            QString::number(monitor.scale),
            u"-t"_s,
            u"ppm"_s,
        };
        if (grab->includePointer) {
            args << u"-c"_s;
        }
        args << u"-"_s;

        qDebug() << "ImagePlatformHyprland: Starting grim" << args;
        timer->start();
        process->start(u"grim"_s, args);
    }
}

void ImagePlatformHyprland::finishGrabSuccess(const QImage &image)
{
    const GrabMode mode = m_activeGrab ? m_activeGrab->grabMode : GrabMode::NoGrabModes;
    abortActiveGrab();

    if (mode == GrabMode::PerScreenImageNative) {
        Q_EMIT newCroppableScreenshotTaken(image);
    } else {
        Q_EMIT newScreenshotTaken(image);
    }
}

void ImagePlatformHyprland::finishGrabFailure(const QString &message)
{
    abortActiveGrab();
    Q_EMIT newScreenshotFailed(message);
}

void ImagePlatformHyprland::abortActiveGrab()
{
    if (!m_activeGrab) {
        return;
    }
    ActiveGrab *grab = m_activeGrab;
    m_activeGrab.clear();
    grab->cancelAll();
    grab->deleteLater();
}

#include "moc_ImagePlatformHyprland.cpp"
