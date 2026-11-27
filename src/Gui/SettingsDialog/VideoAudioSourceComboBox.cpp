/* SPDX-FileCopyrightText: 2026 Spectacle Contributors
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#include "VideoAudioSourceComboBox.h"

#include <KLocalizedString>

#include <QProcess>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

VideoAudioSourceComboBox::VideoAudioSourceComboBox(QWidget *parent)
    : QComboBox(parent)
{
    setObjectName(u"kcfg_videoAudioSource"_s);
    setProperty("kcfg_property", u"currentSource"_s);
    populateSources();
    connect(this, &QComboBox::currentIndexChanged, this, &VideoAudioSourceComboBox::currentSourceChanged);
}

QString VideoAudioSourceComboBox::currentSource() const
{
    return currentData().toString();
}

void VideoAudioSourceComboBox::setCurrentSource(const QString &source)
{
    int idx = findData(source);
    if (idx < 0 && !source.isEmpty()) {
        addItem(source, source);
        idx = count() - 1;
    }
    if (idx >= 0) {
        setCurrentIndex(idx);
    }
}

void VideoAudioSourceComboBox::populateSources()
{
    clear();
    addItem(i18nc("@item:inlistbox", "None (No Audio)"), u"none"_s);
    addItem(i18nc("@item:inlistbox", "System Audio (Default Output Monitor)"), u"default-sink-monitor"_s);
    addItem(i18nc("@item:inlistbox", "Microphone (Default Input)"), u"default-source"_s);

    const QString pactlPath = QStandardPaths::findExecutable(u"pactl"_s);
    if (pactlPath.isEmpty()) {
        return;
    }

    QProcess pactl;
    pactl.start(pactlPath, {u"list"_s, u"short"_s, u"sources"_s});
    if (!pactl.waitForFinished(1500) || pactl.exitCode() != 0) {
        return;
    }

    const QString output = QString::fromUtf8(pactl.readAllStandardOutput());
    const QStringList lines = output.split(u'\n', Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const QStringList cols = line.split(u'\t', Qt::SkipEmptyParts);
        if (cols.size() < 2) {
            continue;
        }
        const QString sourceName = cols.at(1).trimmed();
        if (sourceName.isEmpty() || findData(sourceName) >= 0) {
            continue;
        }
        const QString label = sourceName.endsWith(u".monitor"_s)
            ? i18nc("@item:inlistbox %1 is PipeWire source name", "%1 (Monitor)", sourceName)
            : sourceName;
        addItem(label, sourceName);
    }
}

#include "moc_VideoAudioSourceComboBox.cpp"
