/*
    SPDX-FileCopyrightText: 2026 Spectacle Contributors

    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "ImagePlatformHyprland.h"
#include "ImageMetaData.h"

#include <KLocalizedString>

#include <QColorSpace>
#include <QDebug>
#include <QGuiApplication>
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
#include <limits>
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
    updateSupportedGrabModes();
    if (qApp) {
        connect(qApp, &QGuiApplication::screenAdded, this, &ImagePlatformHyprland::updateSupportedGrabModes);
        connect(qApp, &QGuiApplication::screenRemoved, this, &ImagePlatformHyprland::updateSupportedGrabModes);
    }
}

ImagePlatformHyprland::~ImagePlatformHyprland()
{
    abortActiveGrab();
}

ImagePlatform::GrabModes ImagePlatformHyprland::supportedGrabModes() const
{
    return m_grabModes;
}

void ImagePlatformHyprland::updateSupportedGrabModes()
{
    GrabModes grabModes = GrabMode::AllScreens | GrabMode::ActiveWindow | GrabMode::WindowUnderCursor | GrabMode::PerScreenImageNative;

    if (QGuiApplication::screens().count() > 1) {
        grabModes |= GrabMode::CurrentScreen | GrabMode::AllScreensScaled;
    }

    if (m_grabModes != grabModes) {
        m_grabModes = grabModes;
        Q_EMIT supportedGrabModesChanged();
    }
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

    if (grabMode == GrabMode::NoGrabModes || !supportedGrabModes().testFlag(grabMode)) {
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
        monitor.id = obj.value(u"id"_s).toInt(-1);
        monitor.name = obj.value(u"name"_s).toString();
        monitor.x = obj.value(u"x"_s).toInt();
        monitor.y = obj.value(u"y"_s).toInt();
        monitor.width = obj.value(u"width"_s).toInt();
        monitor.height = obj.value(u"height"_s).toInt();
        monitor.scale = obj.value(u"scale"_s).toDouble(1.0);
        monitor.transform = obj.value(u"transform"_s).toInt(0);
        monitor.activeWorkspaceId = obj.value(u"activeWorkspace"_s).toObject().value(u"id"_s).toInt(-1);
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
            qDebug() << "ImagePlatformHyprland: Monitor" << monitor.name << "uses rotated transform" << monitor.transform
                     << "(logical rect:" << monitor.logicalRect() << ")";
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

const ImagePlatformHyprland::MonitorInfo &ImagePlatformHyprland::monitorForPoint(const QList<MonitorInfo> &monitors, const QPointF &point)
{
    for (const MonitorInfo &monitor : monitors) {
        if (monitor.logicalRect().contains(point)) {
            return monitor;
        }
    }
    for (const MonitorInfo &monitor : monitors) {
        if (monitor.focused) {
            return monitor;
        }
    }
    return monitors.constFirst();
}

QImage ImagePlatformHyprland::scaleCompositeToLogical(const QImage &image)
{
    if (image.isNull() || qFuzzyCompare(image.devicePixelRatio(), 1.0)) {
        return image;
    }

    const QSize targetSize = image.deviceIndependentSize().toSize();
    if (targetSize.isEmpty()) {
        return image;
    }

    const QPointF logicalOrigin = ImageMetaData::logicalXY(image);
    const QString screenName = ImageMetaData::screen(image);

    QImage scaled = image.scaled(targetSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    scaled.setDevicePixelRatio(1.0);
    ImageMetaData::setLogicalXY(scaled, logicalOrigin.x(), logicalOrigin.y());
    if (!screenName.isEmpty()) {
        ImageMetaData::setScreen(scaled, screenName);
    }
    return scaled;
}

void ImagePlatformHyprland::runHyprctlJson(ActiveGrab *grab, const QStringList &args, std::function<void(const QJsonDocument &)> onSuccess)
{
    if (!grab || m_activeGrab != grab) {
        return;
    }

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
    const QString argsDesc = args.join(u' ');

    connect(process, &QProcess::readyReadStandardOutput, grab, [process, state]() {
        state->stdoutData.append(process->readAllStandardOutput());
    });
    connect(process, &QProcess::readyReadStandardError, grab, [process, state]() {
        state->stderrData.append(process->readAllStandardError());
    });

    connect(timer, &QTimer::timeout, this, [this, grab, process, state, argsDesc]() {
        if (state->completed || m_activeGrab != grab) {
            return;
        }
        state->completed = true;
        process->disconnect(grab);
        process->disconnect();
        if (process->state() != QProcess::NotRunning) {
            process->kill();
        }
        qWarning() << "ImagePlatformHyprland: hyprctl" << argsDesc << "timed out after" << s_processTimeoutMs << "ms";
        finishGrabFailure(i18n("Timed out while querying Hyprland with hyprctl %1.", argsDesc));
    });

    connect(process, &QProcess::errorOccurred, this, [this, grab, process, timer, state, argsDesc](QProcess::ProcessError error) {
        if (state->completed || m_activeGrab != grab) {
            return;
        }
        if (error == QProcess::FailedToStart || process->state() == QProcess::NotRunning) {
            state->completed = true;
            timer->stop();
            state->stderrData.append(process->readAllStandardError());
            const QString details = QString::fromLocal8Bit(state->stderrData).trimmed();
            const QString errorMsg = details.isEmpty() ? process->errorString() : details;
            qWarning() << "ImagePlatformHyprland: hyprctl" << argsDesc << "process error:" << error << errorMsg;
            finishGrabFailure(i18n("Failed to run hyprctl: %1", errorMsg));
        }
    });

    connect(process, &QProcess::finished, this, [this, grab, process, timer, state, argsDesc, onSuccess = std::move(onSuccess)](int exitCode, QProcess::ExitStatus exitStatus) {
        if (state->completed || m_activeGrab != grab) {
            return;
        }
        state->completed = true;
        timer->stop();
        state->stdoutData.append(process->readAllStandardOutput());
        state->stderrData.append(process->readAllStandardError());

        if (exitStatus != QProcess::NormalExit || exitCode != 0) {
            const QString stderrText = QString::fromLocal8Bit(state->stderrData).trimmed();
            qWarning() << "ImagePlatformHyprland: hyprctl" << argsDesc << "failed with exit code" << exitCode << "stderr:" << stderrText;
            finishGrabFailure(i18n("hyprctl failed (exit code %1): %2", exitCode, stderrText));
            return;
        }

        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(state->stdoutData, &parseError);
        if (parseError.error != QJsonParseError::NoError) {
            qWarning() << "ImagePlatformHyprland: Failed to parse hyprctl" << argsDesc << "JSON:" << parseError.errorString();
            finishGrabFailure(i18n("Failed to parse hyprctl JSON output: %1", parseError.errorString()));
            return;
        }

        onSuccess(doc);
    });

    qDebug() << "ImagePlatformHyprland: Running hyprctl" << args;
    timer->start();
    process->start(u"hyprctl"_s, args);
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

        handleMonitorsReady(monitors.value());
    });

    qDebug() << "ImagePlatformHyprland: Querying monitors via hyprctl -j monitors";
    timer->start();
    process->start(u"hyprctl"_s, {u"-j"_s, u"monitors"_s});
}

void ImagePlatformHyprland::handleMonitorsReady(const QList<MonitorInfo> &monitors)
{
    ActiveGrab *grab = m_activeGrab;
    if (!grab) {
        return;
    }

    switch (grab->grabMode) {
    case GrabMode::AllScreens:
    case GrabMode::AllScreensScaled:
    case GrabMode::PerScreenImageNative:
        startMonitorCaptures(monitors);
        break;
    case GrabMode::CurrentScreen:
        runHyprctlJson(grab, {u"-j"_s, u"cursorpos"_s}, [this, grab, monitors](const QJsonDocument &doc) {
            if (m_activeGrab != grab) {
                return;
            }
            const QJsonObject obj = doc.object();
            const QPointF cursorPos(obj.value(u"x"_s).toDouble(), obj.value(u"y"_s).toDouble());
            const MonitorInfo &selected = monitorForPoint(monitors, cursorPos);
            startMonitorCaptures({selected});
        });
        break;
    case GrabMode::ActiveWindow:
        runHyprctlJson(grab, {u"-j"_s, u"activewindow"_s}, [this, grab, monitors](const QJsonDocument &doc) {
            if (m_activeGrab != grab) {
                return;
            }
            const QJsonObject obj = doc.object();
            const QString address = obj.value(u"address"_s).toString();
            const QJsonArray atArr = obj.value(u"at"_s).toArray();
            const QJsonArray sizeArr = obj.value(u"size"_s).toArray();
            if (address.isEmpty() || atArr.size() < 2 || sizeArr.size() < 2) {
                finishGrabFailure(i18n("No active window found to capture."));
                return;
            }
            const QRectF winRect(atArr.at(0).toDouble(), atArr.at(1).toDouble(), sizeArr.at(0).toDouble(), sizeArr.at(1).toDouble());
            if (winRect.width() <= 0 || winRect.height() <= 0) {
                finishGrabFailure(i18n("No active window found to capture."));
                return;
            }

            const int monitorId = obj.value(u"monitor"_s).toInt(-1);
            const MonitorInfo *targetMonitor = nullptr;
            for (const MonitorInfo &m : monitors) {
                if (m.id == monitorId) {
                    targetMonitor = &m;
                    break;
                }
            }
            if (!targetMonitor) {
                targetMonitor = &monitorForPoint(monitors, winRect.center());
            }

            const QRectF clamped = winRect.intersected(targetMonitor->logicalRect());
            if (clamped.isEmpty()) {
                finishGrabFailure(i18n("Active window is outside visible monitor bounds."));
                return;
            }
            startGeometryCapture(clamped, targetMonitor->scale, targetMonitor->name, obj.value(u"title"_s).toString());
        });
        break;
    case GrabMode::WindowUnderCursor:
        runHyprctlJson(grab, {u"-j"_s, u"cursorpos"_s}, [this, grab, monitors](const QJsonDocument &cursorDoc) {
            if (m_activeGrab != grab) {
                return;
            }
            const QJsonObject cursorObj = cursorDoc.object();
            const QPointF cursorPos(cursorObj.value(u"x"_s).toDouble(), cursorObj.value(u"y"_s).toDouble());
            const MonitorInfo cursorMonitor = monitorForPoint(monitors, cursorPos);

            runHyprctlJson(grab, {u"-j"_s, u"clients"_s}, [this, grab, cursorPos, cursorMonitor](const QJsonDocument &clientsDoc) {
                if (m_activeGrab != grab) {
                    return;
                }
                if (!clientsDoc.isArray()) {
                    finishGrabFailure(i18n("Unexpected hyprctl clients JSON format."));
                    return;
                }

                struct Candidate {
                    int layerRank = 0; // 2 = pinned, 1 = floating, 0 = tiled
                    int focusHistory = std::numeric_limits<int>::max();
                    QRectF rect;
                    QString title;
                };
                std::optional<Candidate> best;

                for (const QJsonValue &val : clientsDoc.array()) {
                    if (!val.isObject()) {
                        continue;
                    }
                    const QJsonObject obj = val.toObject();
                    if (!obj.value(u"mapped"_s).toBool(false) || obj.value(u"hidden"_s).toBool(false)) {
                        continue;
                    }
                    const int wsId = obj.value(u"workspace"_s).toObject().value(u"id"_s).toInt(-1);
                    if (cursorMonitor.activeWorkspaceId != -1 && wsId != cursorMonitor.activeWorkspaceId) {
                        continue;
                    }
                    const QJsonArray atArr = obj.value(u"at"_s).toArray();
                    const QJsonArray sizeArr = obj.value(u"size"_s).toArray();
                    if (atArr.size() < 2 || sizeArr.size() < 2) {
                        continue;
                    }
                    const QRectF rect(atArr.at(0).toDouble(), atArr.at(1).toDouble(), sizeArr.at(0).toDouble(), sizeArr.at(1).toDouble());
                    if (rect.width() <= 0 || rect.height() <= 0 || !rect.contains(cursorPos)) {
                        continue;
                    }

                    const int layerRank = obj.value(u"pinned"_s).toBool(false) ? 2 : (obj.value(u"floating"_s).toBool(false) ? 1 : 0);
                    const int focusHistory = obj.value(u"focusHistoryID"_s).toInt(std::numeric_limits<int>::max());
                    const Candidate cand{layerRank, focusHistory, rect, obj.value(u"title"_s).toString()};

                    if (!best.has_value() || cand.layerRank > best->layerRank
                        || (cand.layerRank == best->layerRank && cand.focusHistory < best->focusHistory)) {
                        best = cand;
                    }
                }

                if (!best.has_value()) {
                    finishGrabFailure(i18n("No window found under the cursor."));
                    return;
                }

                const QRectF clamped = best->rect.intersected(cursorMonitor.logicalRect());
                if (clamped.isEmpty()) {
                    finishGrabFailure(i18n("Window under cursor is outside visible monitor bounds."));
                    return;
                }
                startGeometryCapture(clamped, cursorMonitor.scale, cursorMonitor.name, best->title);
            });
        });
        break;
    default:
        finishGrabFailure(i18n("Capture mode not supported by the Hyprland backend yet"));
        break;
    }
}

void ImagePlatformHyprland::startGeometryCapture(const QRectF &logicalRect, double scale, const QString &screenName, const QString &windowTitle)
{
    ActiveGrab *grab = m_activeGrab;
    if (!grab) {
        return;
    }

    const int x = static_cast<int>(std::floor(logicalRect.x()));
    const int y = static_cast<int>(std::floor(logicalRect.y()));
    const int w = std::max(1, static_cast<int>(std::ceil(logicalRect.right())) - x);
    const int h = std::max(1, static_cast<int>(std::ceil(logicalRect.bottom())) - y);
    const QString geometry = QStringLiteral("%1,%2 %3x%4").arg(x).arg(y).arg(w).arg(h);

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

    connect(process, &QProcess::readyReadStandardOutput, grab, [process, state]() {
        state->stdoutData.append(process->readAllStandardOutput());
    });
    connect(process, &QProcess::readyReadStandardError, grab, [process, state]() {
        state->stderrData.append(process->readAllStandardError());
    });

    connect(timer, &QTimer::timeout, this, [this, grab, process, state, geometry]() {
        if (state->completed || m_activeGrab != grab) {
            return;
        }
        state->completed = true;
        process->disconnect(grab);
        process->disconnect();
        if (process->state() != QProcess::NotRunning) {
            process->kill();
        }
        qWarning() << "ImagePlatformHyprland: grim timed out capturing geometry" << geometry;
        finishGrabFailure(i18n("grim timed out capturing geometry %1", geometry));
    });

    connect(process, &QProcess::errorOccurred, this, [this, grab, process, timer, state, geometry](QProcess::ProcessError error) {
        if (state->completed || m_activeGrab != grab) {
            return;
        }
        if (error == QProcess::FailedToStart || process->state() == QProcess::NotRunning) {
            state->completed = true;
            timer->stop();
            state->stderrData.append(process->readAllStandardError());
            const QString stderrText = QString::fromLocal8Bit(state->stderrData).trimmed();
            const QString details = stderrText.isEmpty() ? process->errorString() : stderrText;
            qWarning() << "ImagePlatformHyprland: grim failed for geometry" << geometry << ":" << details;
            finishGrabFailure(i18n("Failed to capture geometry %1 with grim: %2", geometry, details));
        }
    });

    connect(process,
            &QProcess::finished,
            this,
            [this, grab, process, timer, state, geometry, scale, x, y, screenName, windowTitle](int exitCode, QProcess::ExitStatus exitStatus) {
                if (state->completed || m_activeGrab != grab) {
                    return;
                }
                state->completed = true;
                timer->stop();
                state->stdoutData.append(process->readAllStandardOutput());
                state->stderrData.append(process->readAllStandardError());
                const QString stderrText = QString::fromLocal8Bit(state->stderrData).trimmed();

                if (exitStatus != QProcess::NormalExit || exitCode != 0) {
                    qWarning() << "ImagePlatformHyprland: grim failed for geometry" << geometry << "exit code" << exitCode << "stderr:" << stderrText;
                    finishGrabFailure(i18n("grim failed for geometry %1 (exit code %2): %3", geometry, exitCode, stderrText));
                    return;
                }

                if (state->stdoutData.isEmpty()) {
                    qWarning() << "ImagePlatformHyprland: grim produced empty output for geometry" << geometry;
                    finishGrabFailure(i18n("grim produced empty output for geometry %1", geometry));
                    return;
                }

                QImage image;
                if (!image.loadFromData(state->stdoutData, "PPM") || image.isNull()) {
                    qWarning() << "ImagePlatformHyprland: Failed to decode PPM image for geometry" << geometry;
                    finishGrabFailure(i18n("Failed to decode grim PPM output for geometry %1", geometry));
                    return;
                }

                image.setColorSpace(QColorSpace::SRgb);
                image.setDevicePixelRatio(scale);
                ImageMetaData::setLogicalXY(image, x, y);
                if (!screenName.isEmpty()) {
                    ImageMetaData::setScreen(image, screenName);
                }
                if (!windowTitle.isEmpty()) {
                    ImageMetaData::setWindowTitle(image, windowTitle);
                }

                qDebug() << "ImagePlatformHyprland: Captured geometry" << geometry << "pixelSize:" << image.size() << "dpr:" << image.devicePixelRatio()
                         << "title:" << windowTitle;
                finishGrabSuccess(image);
            });

    QStringList args{
        u"-g"_s,
        geometry,
        u"-s"_s,
        QString::number(scale),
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

            QImage finalImage = composeImages(grab->captures);
            if (finalImage.isNull()) {
                qWarning() << "ImagePlatformHyprland: Failed to compose captured monitor images";
                finishGrabFailure(i18n("Failed to compose screenshot from captured monitors."));
                return;
            }

            if (grab->grabMode == GrabMode::AllScreensScaled) {
                finalImage = scaleCompositeToLogical(finalImage);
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
