// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
//
// ApiCommon — единый слой полей онлайн-источников (чистый заголовок).
// Порт из оригинального QueMusic (BroNekoX/QueMusic, api/ApiCommon.h):
// плагины Spotify/Apple Music возвращают те же структуры, что ждёт хост.
#ifndef QUEPLUGINS_APICOMMON_H
#define QUEPLUGINS_APICOMMON_H

#include <QJsonObject>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <utility>

namespace ApiCommon {

inline const QString kTitle     = QStringLiteral("title");
inline const QString kArtist    = QStringLiteral("artist");
inline const QString kCover     = QStringLiteral("cover");
inline const QString kHash      = QStringLiteral("hash");
inline const QString kHashHq    = QStringLiteral("hashhq");
inline const QString kHashSq    = QStringLiteral("hashsq");
inline const QString kPaytype   = QStringLiteral("paytype");
inline const QString kDuration  = QStringLiteral("duration"); // секунды
inline const QString kAlbum     = QStringLiteral("album");
inline const QString kPlaycount = QStringLiteral("playcount");

// Единственная допустимая пара значений: 0 = бесплатно, 3 = нужна подписка.
// Потребители хоста (VIP-бейдж, фильтр «только бесплатные») распознают только 3.
inline constexpr int kPaytypeFree = 0;
inline constexpr int kPaytypePaid = 3;

// Быстрый конструктор унифицированной карточки песни/плейлиста
// (hashhq/hashsq по умолчанию повторяют hash).
inline QVariantMap song(QString title, QString artist, QString cover, QString hash,
                        int duration = 0, QString album = QString(),
                        QString hashhq = QString(), QString hashsq = QString(),
                        int paytype = 0, qint64 playcount = 0)
{
    hashhq = hashhq.isEmpty() ? hash : hashhq;
    hashsq = hashsq.isEmpty() ? hash : hashsq;
    return {{kTitle, std::move(title)}, {kArtist, std::move(artist)},
            {kCover, std::move(cover)}, {kHash, std::move(hash)},
            {kHashHq, std::move(hashhq)}, {kHashSq, std::move(hashsq)},
            {kPaytype, paytype}, {kDuration, duration},
            {kAlbum, std::move(album)}, {kPlaycount, playcount}};
}

// Обёртка списка: { info: [...] } — контракт resultReady хоста.
inline QVariantMap listResult(QVariantList items)
{
    return {{QStringLiteral("info"), std::move(items)}};
}

// Версия с пробросом ошибки транспорта: хост отличает сбой от «нет данных».
inline QVariantMap listResult(QVariantList items, const QJsonObject &json)
{
    QVariantMap result = listResult(std::move(items));
    if (json.contains(QStringLiteral("error")))
        result.insert(QStringLiteral("error"), json.value(QStringLiteral("error")));
    return result;
}

// Стандартный LRC: одна строка может нести несколько таймкодов,
// принимаются [mm:ss.xx] и [mm:ss.xxx]. Результат — [{time:мс, text}],
// отсортировано по времени (контракт getLyricInfo хоста).
inline QVariantList parseLrc(const QString &text)
{
    static const QRegularExpression timestamp(
        QStringLiteral("\\[(\\d{1,3}):(\\d{1,2})(?:[.:](\\d{1,3}))?\\]"));

    QVariantList result;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty())
            continue;

        QList<qlonglong> times;
        int end = 0;
        QRegularExpressionMatchIterator it = timestamp.globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch match = it.next();
            int ms = 0;
            const QString fraction = match.captured(3);
            if (fraction.size() == 1)
                ms = fraction.toInt() * 100;
            else if (fraction.size() == 2)
                ms = fraction.toInt() * 10;
            else if (!fraction.isEmpty())
                ms = fraction.left(3).toInt();
            times << (match.captured(1).toLongLong() * 60 + match.captured(2).toLongLong()) * 1000 + ms;
            end = match.capturedEnd();
        }
        if (times.isEmpty())
            continue;

        const QString lyric = line.mid(end).trimmed();
        if (lyric.isEmpty())
            continue;
        for (qlonglong time : std::as_const(times))
            result << QVariantMap{{QStringLiteral("time"), time}, {QStringLiteral("text"), lyric}};
    }

    std::sort(result.begin(), result.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value(QStringLiteral("time")).toLongLong()
             < b.toMap().value(QStringLiteral("time")).toLongLong();
    });
    return result;
}

} // namespace ApiCommon

#endif // QUEPLUGINS_APICOMMON_H
