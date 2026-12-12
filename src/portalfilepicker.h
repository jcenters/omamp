#pragma once

#include <QObject>
#include <QString>

// Opens a native folder chooser through xdg-desktop-portal over D-Bus
// (org.freedesktop.portal.FileChooser) so Omamp never falls back to QFileDialog.
class PortalFilePicker : public QObject {
    Q_OBJECT

public:
    explicit PortalFilePicker(QObject *parent = nullptr);
    void chooseFolder(const QString &title);

signals:
    void folderChosen(const QString &path);
    void failed(const QString &error);

private slots:
    void onPortalResponse(uint response, const QVariantMap &results);

private:
    QString m_activeRequestPath;
};
