// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
//
// Общая часть HTTP-запросов плагинов-источников: единые UA/Referer/Cookie,
// таймаут 15s, колбэк даже при сбое (чтобы хост сбросил состояние загрузки).
// База — api/ApiHttp.h хоста QueMusic; добавлены extraHeaders в getJson
// (нужны Spotify/Apple: Authorization, Origin, Media-User-Token) и send()
// для произвольных глаголов (PUT/DELETE лайков Spotify).
#pragma once

#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

#include <functional>
#include <utility>

namespace ApiHttp {

inline void get(QNetworkAccessManager *nam, QObject *context, const QUrl &url,
                const QByteArray &userAgent, const QByteArray &referer,
                const QByteArray &cookie,
                std::function<void(const QByteArray &, QNetworkReply::NetworkError)> done,
                const QList<QPair<QByteArray, QByteArray>> &extraHeaders = {})
{
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", userAgent);
    request.setRawHeader("Referer", referer);
    request.setRawHeader("Accept-Encoding", "identity");
    request.setTransferTimeout(15000);
    // Учётные данные не уходят на незашифрованные эндпоинты: Cookie только поверх https.
    if (!cookie.isEmpty() && url.scheme() == QLatin1String("https"))
        request.setRawHeader("Cookie", cookie);
    for (const auto &header : extraHeaders)
        request.setRawHeader(header.first, header.second);

    QNetworkReply *reply = nam->get(request);
    QObject::connect(context, &QObject::destroyed, reply, &QNetworkReply::abort);
    QObject::connect(reply, &QNetworkReply::finished, context, [reply, done = std::move(done)] {
        const QNetworkReply::NetworkError error = reply->error();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        // Сервер может закрыть соединение сразу после полного ответа — Qt рапортует
        // RemoteHostClosedError, хотя данные целы.
        const bool accepted = error == QNetworkReply::NoError
                              || (httpStatus >= 200 && httpStatus < 300 && !body.isEmpty());
        if (!accepted) {
            // Логируем только scheme://host/path: в query могут быть токены.
            QUrl clean = reply->url();
            clean.setQuery(QString());
            qWarning() << "[api] ошибка запроса:" << reply->errorString() << clean.toString();
        }
        reply->deleteLater();
        done(body, accepted ? QNetworkReply::NoError : error);
    });
}

// JSON-версия: при транспортном сбое добавляет ключ "error", чтобы вызывающий
// код отличал сбой сети от «успех, но данных нет».
inline void getJson(QNetworkAccessManager *nam, QObject *context, const QUrl &url,
                    const QByteArray &userAgent, const QByteArray &referer,
                    const QByteArray &cookie, std::function<void(const QJsonObject &)> done,
                    const QList<QPair<QByteArray, QByteArray>> &extraHeaders = {})
{
    get(nam, context, url, userAgent, referer, cookie,
        [done = std::move(done)](const QByteArray &body, QNetworkReply::NetworkError error) {
            QJsonObject object = QJsonDocument::fromJson(body).object();
            if (error != QNetworkReply::NoError)
                object.insert(QStringLiteral("error"), int(error));
            done(object);
        }, extraHeaders);
}

// Произвольный глагол (PUT/DELETE/POST): колбэк получает HTTP-статус и тело.
// Статус 0 = транспортный сбой.
inline void send(QNetworkAccessManager *nam, QObject *context, const QByteArray &verb,
                 const QUrl &url, const QList<QPair<QByteArray, QByteArray>> &headers,
                 const QByteArray &body, std::function<void(int, const QByteArray &)> done)
{
    QNetworkRequest request(url);
    request.setRawHeader("Accept-Encoding", "identity");
    request.setTransferTimeout(15000);
    for (const auto &header : headers)
        request.setRawHeader(header.first, header.second);

    QNetworkReply *reply = nam->sendCustomRequest(request, verb, body);
    QObject::connect(context, &QObject::destroyed, reply, &QNetworkReply::abort);
    QObject::connect(reply, &QNetworkReply::finished, context, [reply, done = std::move(done)] {
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray data = reply->readAll();
        if (reply->error() != QNetworkReply::NoError && httpStatus == 0) {
            QUrl clean = reply->url();
            clean.setQuery(QString());
            qWarning() << "[api] ошибка запроса:" << reply->errorString() << clean.toString();
        }
        reply->deleteLater();
        done(httpStatus, data);
    });
}

} // namespace ApiHttp
