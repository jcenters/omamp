#include "portalfilepicker.h"

#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QUuid>
#include <QUrl>
#include <utility>

namespace {
constexpr auto service = "org.freedesktop.portal.Desktop";
constexpr auto request = "org.freedesktop.portal.Request";
constexpr auto desktop = "/org/freedesktop/portal/desktop";
}

PortalFilePicker::PortalFilePicker(QObject *parent) : QObject(parent) {}
PortalFilePicker::~PortalFilePicker() { releaseRequest(true); }

bool PortalFilePicker::subscribe(const QString &path) {
    m_activeRequestPath = path;
    return QDBusConnection::sessionBus().connect(service, path, request, "Response", this,
                                                  SLOT(onPortalResponse(uint,QVariantMap,QDBusMessage)));
}

void PortalFilePicker::releaseRequest(bool close) {
    if (m_activeRequestPath.isEmpty())
        return;
    auto bus = QDBusConnection::sessionBus();
    const auto path = std::exchange(m_activeRequestPath, QString{});
    bus.disconnect(service, path, request, "Response", this,
                   SLOT(onPortalResponse(uint,QVariantMap,QDBusMessage)));
    if (close)
        bus.send(QDBusMessage::createMethodCall(service, path, request, "Close"));
}

void PortalFilePicker::chooseFolder(const QString &title) {
    releaseRequest(true);
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        emit failed(tr("Session D-Bus is not available."));
        return;
    }

    const QString token = QStringLiteral("omamp_") + QUuid::createUuid().toString(QUuid::Id128);
    const QString sender = bus.baseService().mid(1).replace('.', '_');
    if (!subscribe(QStringLiteral("%1/request/%2/%3").arg(desktop, sender, token))) {
        releaseRequest(false);
        emit failed(tr("Could not open folder picker: %1").arg(bus.lastError().message()));
        return;
    }
    QVariantMap options{{QStringLiteral("handle_token"), token}, {QStringLiteral("directory"), true},
                        {QStringLiteral("modal"), true}};
    auto call = QDBusMessage::createMethodCall(service, desktop, "org.freedesktop.portal.FileChooser", "OpenFile");
    call << QString() << title << options;
    QDBusReply<QDBusObjectPath> reply = bus.call(call);
    if (!reply.isValid()) {
        releaseRequest(false);
        emit failed(tr("Could not open folder picker: %1").arg(reply.error().message()));
    } else if (reply.value().path() != m_activeRequestPath) {
        // Older portals can return a handle unrelated to handle_token.
        releaseRequest(false);
        if (!subscribe(reply.value().path())) {
            releaseRequest(true);
            emit failed(tr("Could not open folder picker: %1").arg(bus.lastError().message()));
        }
    }
}

void PortalFilePicker::onPortalResponse(uint response, const QVariantMap &results, const QDBusMessage &message) {
    // A superseded request's signal may already be queued on the GUI thread.
    if (message.path() != m_activeRequestPath)
        return;
    releaseRequest(false);
    if (response != 0)
        return;

    const QStringList uris = results.value(QStringLiteral("uris")).toStringList();
    if (uris.isEmpty())
        return;
    const QUrl url(uris.constFirst());
    const QString localPath = url.isLocalFile() ? url.toLocalFile() : uris.constFirst();
    if (!localPath.isEmpty())
        emit folderChosen(localPath);
}
