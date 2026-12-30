#pragma once
#include <QTcpServer>
#include <QTcpSocket>
#include <functional>

// Each synthetic response closes its connection. An empty response holds it open.
class SyncHttpStub : public QTcpServer {
  public:
    QList<QByteArray> requests;
    std::function<QByteArray(int)> response;

    SyncHttpStub() {
        connect(this, &QTcpServer::newConnection, this, [this]() {
            auto* client = nextPendingConnection();
            connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
            connect(client, &QTcpSocket::readyRead, this, [this, client, request = QByteArray{}]() mutable {
                request += client->readAll();
                const auto end = request.indexOf("\r\n\r\n");
                if (end < 0 || (request.startsWith("POST") && request.size() < end + 6))
                    return;
                requests.append(request);
                const auto reply = response ? response(requests.size() - 1) : QByteArray{};
                if (!reply.isEmpty()) {
                    client->write(reply);
                    client->disconnectFromHost();
                }
            });
        });
        if (!listen(QHostAddress::LocalHost))
            qFatal("Could not start loopback test fixture");
    }

    static QByteArray http(const QByteArray& body, int status = 200, const QByteArray& headers = {}) {
        return "HTTP/1.1 " + QByteArray::number(status) + " Test\r\nConnection: close\r\nContent-Type: application/json\r\n" + headers +
               "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
    }
};
