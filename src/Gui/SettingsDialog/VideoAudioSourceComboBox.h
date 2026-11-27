/* SPDX-FileCopyrightText: 2026 Spectacle Contributors
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#pragma once

#include <QComboBox>
#include <QString>

class VideoAudioSourceComboBox : public QComboBox
{
    Q_OBJECT
    Q_PROPERTY(QString currentSource READ currentSource WRITE setCurrentSource NOTIFY currentSourceChanged USER true)

public:
    explicit VideoAudioSourceComboBox(QWidget *parent = nullptr);

    QString currentSource() const;
    void setCurrentSource(const QString &source);

Q_SIGNALS:
    void currentSourceChanged();

private:
    void populateSources();
};
