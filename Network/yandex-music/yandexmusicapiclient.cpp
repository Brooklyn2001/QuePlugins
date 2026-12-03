/* This file is part of Clementine.

   Clementine is free software: you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.

   Clementine is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with Clementine.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "yandexmusicapiclient.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QMessageAuthenticationCode>
#include <QNetworkRequest>
#include <QSet>
#include <QStringList>
#include <QUrlQuery>
#include <QXmlStreamReader>

const char* YandexMusicApiClient::kApiBase = "https://api.music.yandex.ru";
const char* YandexMusicApiClient::kOAuthUrl = "https://oauth.yandex.ru/token";
const char* YandexMusicApiClient::kClientId =
    "23cabbbdc6cd418abb4b39c32c41195d";
const char* YandexMusicApiClient::kRedirectUri =
    "https://music.yandex.ru/redirect_oauth";
const char* YandexMusicApiClient::kAccountBase =
    "https://oauth.yandex.ru/authorize";

YandexMusicApiClient::YandexMusicApiClient(QObject* parent)
    : QObject(parent) {
  network_ = new QNetworkAccessManager(this);
}

void YandexMusicApiClient::SetToken(const QString& token) {
  token_ = token.trimmed();
}

void YandexMusicApiClient::Request(const QUrl& url,
                                   const QByteArray* postBody, Callback cb) {
  QNetworkRequest request(url);
  request.setHeader(QNetworkRequest::ContentTypeHeader,
                    postBody ? "application/x-www-form-urlencoded"
                             : "application/json");
  if (!token_.isEmpty()) {
    request.setRawHeader("Authorization", ("OAuth " + token_).toUtf8());
  }
  request.setRawHeader("User-Agent",
                       "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                       "AppleWebKit/537.36 (KHTML, like Gecko) "
                       "Chrome/124.0.0.0 Safari/537.36");
  request.setRawHeader("Origin", "https://music.yandex.ru");
  request.setRawHeader("Referer", "https://music.yandex.ru/");

  QNetworkReply* reply = postBody ? network_->post(request, *postBody)
                                  : network_->get(request);
  connect(reply, &QNetworkReply::finished, this, [this, reply, cb]() {
    reply->deleteLater();

    int statusCode =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() != QNetworkReply::NoError) {
      cb(false, QJsonDocument(),
         QString("Network error: %1 (HTTP %2)")
             .arg(reply->errorString())
             .arg(statusCode));
      return;
    }

    if (statusCode >= 400) {
      cb(false, QJsonDocument(),
         QString("HTTP %1: %2")
             .arg(statusCode)
             .arg(QString::fromUtf8(reply->readAll()).trimmed()));
      return;
    }

    QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    // Официальный API оборачивает данные в верхнеуровневое поле "result".
    // Снимаем эту обёртку, чтобы клиенты работали с самими данными.
    if (doc.isObject() && doc.object().contains("result")) {
      const QJsonValue result = doc.object().value("result");
      if (result.isArray()) {
        doc = QJsonDocument(result.toArray());
      } else if (result.isObject()) {
        doc = QJsonDocument(result.toObject());
      }
    }
    cb(!doc.isNull(), doc, QString());
  });
}

// Рабочий хост официального API Яндекса. Путь формируется без префикса
// версии (например /account/status, /users/<uid>/playlists/list).
const char* YandexMusicApiClient::kApiV1 = "";

void YandexMusicApiClient::GetAlbums(int limit, int offset, Callback cb) {
  Q_UNUSED(limit);
  Q_UNUSED(offset);
  Request(
      QUrl(QString("%1/users/%2/likes/albums").arg(kApiBase).arg(uid_)),
      nullptr,
      [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
        // result — массив {"id": <albumId>, "timestamp": "..."}: самих
        // данных альбома здесь нет, их догружаем отдельными /albums/<id>.
        QJsonDocument out;
        if (!ok) {
          cb(false, out, err);
          return;
        }
        QJsonArray ids = doc.array();
        if (ids.isEmpty()) {
          cb(true, QJsonDocument(QJsonObject{{"items", QJsonArray()}}), QString());
          return;
        }
        QList<long> albumIds;
        for (const QJsonValue& v : ids) {
          long id = v.toObject().value("id").toVariant().toLongLong();
          if (id > 0) albumIds.append(id);
        }
        if (albumIds.isEmpty()) {
          cb(true, QJsonDocument(QJsonObject{{"items", QJsonArray()}}), QString());
          return;
        }
        // Асинхронно загружаем полные альбомы и отдаём по готовности всех.
        struct Ctx { int pending; QJsonArray albums; };
        Ctx* ctx = new Ctx{static_cast<int>(albumIds.size()), QJsonArray()};
        for (long id : albumIds) {
          Request(QUrl(QString("%1/albums/%2").arg(kApiBase).arg(id)), nullptr,
                  [this, cb, ctx](bool ok2, const QJsonDocument& d2,
                                  const QString&) {
                    if (ok2) ctx->albums.append(d2.object());
                    if (--ctx->pending == 0) {
                      cb(true, QJsonDocument(QJsonObject{{"items", ctx->albums}}),
                         QString());
                      delete ctx;
                    }
                  });
        }
      });
}

void YandexMusicApiClient::GetAlbumTracks(long albumId, int limit, int offset,
                                          Callback cb) {
  Q_UNUSED(limit);
  Q_UNUSED(offset);
  Request(
      QUrl(QString("%1%2/albums/%3/with-tracks").arg(kApiBase, kApiV1).arg(albumId)),
      nullptr,
      [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
        QJsonDocument out;
        if (ok) {
          // result.volumes = [[track, ...], ...] — распрямляем в один массив
          QJsonArray flat;
          const QJsonArray volumes = doc.object().value("volumes").toArray();
          for (const QJsonValue& disk : volumes) {
            const QJsonArray tracks = disk.toArray();
            for (const QJsonValue& t : tracks) flat.append(t);
          }
          out = QJsonDocument(QJsonObject{{"items", flat}});
        }
        cb(ok, out, err);
      });
}

void YandexMusicApiClient::GetArtists(int limit, int offset, Callback cb) {
  Q_UNUSED(limit);
  Q_UNUSED(offset);
  Request(
      QUrl(QString("%1/users/%2/likes/artists").arg(kApiBase).arg(uid_)),
      nullptr,
      [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
        // result — массив полных объектов артистов напрямую.
        QJsonDocument out =
            QJsonDocument(QJsonObject{{"items", doc.array()}});
        cb(ok, out, err);
      });
}

void YandexMusicApiClient::GetPlaylists(int limit, int offset, Callback cb) {
  Q_UNUSED(limit);
  Q_UNUSED(offset);
  Request(
      QUrl(QString("%1%2/users/%3/playlists/list").arg(kApiBase, kApiV1).arg(uid_)),
      nullptr,
      [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
        QJsonDocument out;
        if (ok) {
          // playlists/list возвращает result как массив плейлистов
          out = QJsonDocument(
              QJsonObject{{"items", doc.array()}});
        }
        cb(ok, out, err);
      });
}

void YandexMusicApiClient::GetPlaylistTracks(long playlistId, int limit,
                                             int offset, Callback cb) {
  Q_UNUSED(limit);
  Q_UNUSED(offset);
  Request(
      QUrl(QString("%1/users/%2/playlists/%3")
               .arg(kApiBase)
               .arg(uid_)
               .arg(playlistId)),
      nullptr,
      [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
        QJsonDocument out;
        if (ok) {
          // result.tracks — массив обёрток {"track": {...}, ...}: сам трек
          // вложен в поле "track". Распрямляем их в плоский массив, чтобы
          // парсер треков получал объекты напрямую (как для альбомов).
          QJsonArray flat;
          const QJsonArray tracks =
              doc.object().value("tracks").toArray();
          for (const QJsonValue& entry : tracks) {
            const QJsonValue tr = entry.toObject().value("track");
            if (tr.isObject()) flat.append(tr);
          }
          out = QJsonDocument(QJsonObject{{"items", flat}});
        }
        cb(ok, out, err);
      });
}

void YandexMusicApiClient::GetPlaylistSongs(long uid, long kind, Callback cb) {
  Request(QUrl(QString("%1/users/%2/playlists/%3").arg(kApiBase).arg(uid).arg(kind)),
          nullptr,
          [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
            QJsonDocument out;
            if (ok) {
              // result — объект Playlist, треки в "tracks" как [{track: {...}}]
              const QJsonArray tracks =
                  doc.object().value("tracks").toArray();
              QJsonArray flat;
              for (const QJsonValue& entry : tracks) {
                const QJsonValue tr = entry.toObject().value("track");
                if (tr.isObject()) flat.append(tr);
              }
              out = QJsonDocument(QJsonObject{{"items", flat}});
            }
            cb(ok, out, err);
          });
}

void YandexMusicApiClient::GetPlaylist(long uid, long kind, Callback cb) {
  Request(QUrl(QString("%1/users/%2/playlists/%3").arg(kApiBase).arg(uid).arg(kind)),
          nullptr, cb);
}

void YandexMusicApiClient::GetGenres(Callback cb) {
  Request(QUrl(QString("%1/genres").arg(kApiBase)), nullptr, cb);
}

void YandexMusicApiClient::GetFeed(Callback cb) {
  Request(QUrl(QString("%1/feed").arg(kApiBase)), nullptr,
          [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
            QJsonDocument out;
            if (ok) {
              // result → снимаем к generatedPlaylists[] (элементы — блоки,
              // внутри data лежит GeneratedPlaylist).
              out = QJsonDocument(
                  QJsonObject{{"generatedPlaylists",
                               doc.object().value("generatedPlaylists").toArray()}});
            }
            cb(ok, out, err);
          });
}

void YandexMusicApiClient::GetLanding(const QString& blocks, Callback cb) {
  QUrl url(QString("%1/landing3").arg(kApiBase));
  url.setQuery(QString("blocks=%1").arg(blocks));
  Request(url, nullptr, cb);
}

void YandexMusicApiClient::GetTagPlaylistIds(const QString& tagId, Callback cb) {
  Request(QUrl(QString("%1/tags/%2/playlist-ids").arg(kApiBase, tagId)), nullptr,
          [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
            QJsonDocument out;
            if (ok) {
              // result → {"uid":..., "kind":...} пары в ids[]
              out = QJsonDocument(
                  QJsonObject{{"ids", doc.object().value("ids").toArray()}});
            }
            cb(ok, out, err);
          });
}

void YandexMusicApiClient::GetLikedTracks(int limit, int offset, Callback cb) {
  Q_UNUSED(limit);
  Q_UNUSED(offset);
  Request(
      QUrl(QString("%1/users/%2/likes/tracks?page=0&pageSize=1000")
               .arg(kApiBase)
               .arg(uid_)),
      nullptr,
      [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
        QJsonDocument out;
        if (ok) {
          // result.library.tracks — массив {"id","albumId","timestamp"}:
          // полных данных трека здесь нет, догружаем через /tracks по id.
          out = QJsonDocument(
              QJsonObject{{"items", doc.object().value("library")
                                         .toObject()
                                         .value("tracks")
                                         .toArray()}});
        }
        cb(ok, out, err);
      });
}

void YandexMusicApiClient::AddLikedTrack(long trackId, Callback cb) {
  SetLikedTrack(trackId, true, cb);
}

void YandexMusicApiClient::RemoveLikedTrack(long trackId, Callback cb) {
  SetLikedTrack(trackId, false, cb);
}

void YandexMusicApiClient::SetLikedTrack(long trackId, bool like, Callback cb) {
  if (uid_ <= 0) {
    cb(false, QJsonDocument(), QStringLiteral("нет uid (не авторизован)"));
    return;
  }
  // API лайков ожидает JSON {"track-ids":[id,...]} (form-urlencoded -> HTTP 400).
  // Сервер/в пункте add|remove ждёт JSON {"trackId": <id>};
  // неверное имя поля (track-ids) даёт 400 "Parameter value is not set".
  const QJsonObject obj{{QStringLiteral("trackId"), QJsonValue(static_cast<double>(trackId))}};
  const QByteArray body = QJsonDocument(obj).toJson(QJsonDocument::Compact);

  QUrl url(QString("%1/users/%2/likes/tracks/%3")
               .arg(kApiBase)
               .arg(uid_)
               .arg(like ? "add" : "remove"));
  QNetworkRequest req{ url };
  req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
  req.setRawHeader("User-Agent",
                   "Yandex-Music-API");
  req.setRawHeader("X-Yandex-Music-Client",
                   "YandexMusicDesktopAppWindows/5.95.0");
  req.setRawHeader("Origin", "https://music.yandex.ru");
  req.setRawHeader("Referer", "https://music.yandex.ru/");
  if (!token_.isEmpty())
    req.setRawHeader("Authorization", ("OAuth " + token_).toUtf8());

  QNetworkReply* reply = network_->post(req, body);
  connect(reply, &QNetworkReply::finished, this,
          [this, reply, cb]() {
            reply->deleteLater();
            const int statusCode =
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QByteArray data = reply->readAll();
            if (reply->error() != QNetworkReply::NoError || statusCode >= 400) {
              qWarning() << "[yandex] /likes HTTP" << statusCode
                         << "тело:" << QString::fromUtf8(data).left(200);
              cb(false, QJsonDocument(),
                 QString("HTTP %1: %2")
                     .arg(statusCode)
                     .arg(QString::fromUtf8(data).trimmed()));
              return;
            }
            cb(true, QJsonDocument::fromJson(data), QString());
          });
}

void YandexMusicApiClient::GetTracksByIds(const QList<long>& ids, Callback cb) {
  if (ids.isEmpty()) {
    cb(true, QJsonDocument(QJsonObject{{"items", QJsonArray()}}), QString());
    return;
  }
  QStringList strIds;
  for (long id : ids) strIds.append(QString::number(id));

  QUrl url(QString("%1/tracks").arg(kApiBase));
  url.setQuery(QString("trackIds=%1").arg(strIds.join(",")));

  Request(url, nullptr,
          [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
            QJsonDocument out;
            if (ok) {
              // result — массив полных объектов треков напрямую.
              out = QJsonDocument(QJsonObject{{"items", doc.array()}});
            }
            cb(ok, out, err);
          });
}

void YandexMusicApiClient::GetMyWave(Callback cb) {
  Request(
      QUrl(QString("%1/rotor/station/user:onyourwave/tracks?settings2=true")
               .arg(kApiBase)),
      nullptr,
      [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
        QJsonDocument out;
        if (ok) {
          // result.sequence — массив {"type":..., "track": {...}}: сам трек
          // вложен в поле "track". Распрямляем в плоский массив.
          QJsonArray flat;
          const QJsonArray sequence =
              doc.object().value("sequence").toArray();
          for (const QJsonValue& entry : sequence) {
            const QJsonValue tr = entry.toObject().value("track");
            if (tr.isObject()) flat.append(tr);
          }
          out = QJsonDocument(QJsonObject{{"items", flat}});
        }
        cb(ok, out, err);
      });
}

void YandexMusicApiClient::GetRotorTracks(const QString& stationId,
                                          Callback cb) {
  Request(
      QUrl(QString("%1/rotor/station/%2/tracks?settings2=true")
               .arg(kApiBase, stationId)),
      nullptr,
      [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
        QJsonDocument out;
        if (ok) {
          // result.sequence — массив {"type":..., "track": {...}}: сам трек
          // вложен в поле "track". Распрямляем в плоский массив.
          QJsonArray flat;
          const QJsonArray sequence =
              doc.object().value("sequence").toArray();
          for (const QJsonValue& entry : sequence) {
            const QJsonValue tr = entry.toObject().value("track");
            if (tr.isObject()) flat.append(tr);
          }
          out = QJsonDocument(QJsonObject{{"items", flat}});
        }
        cb(ok, out, err);
      });
}

void YandexMusicApiClient::GetRadios(int limit, int offset, Callback cb) {
  Q_UNUSED(limit);
  Q_UNUSED(offset);
  Request(
      QUrl(QString("%1/rotor/stations/list").arg(kApiBase)),
      nullptr,
      [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
        QJsonDocument out;
        if (ok) {
          // /rotor/stations/list возвращает массив обёрток вида
          // {"station": {...}, "settings": {...}, ...} — сама станция лежит
          // в поле "station". Распрямляем в плоский массив станций.
          static const QSet<QString> kMainGenres = {
              "pop",     "ruspop",   "rock",        "allrock", "rap",  "rnb",
              "dance",   "electronics", "techno",   "house",   "trance",
              "dubstep", "dnb",      "edmgenre",    "classicalmusic", "classical",
              "jazz",    "blues",    "funk",        "soul",    "disco",
              "metal",   "hardrock", "punk",        "alternative", "indie",
              "folk",    "reggae",   "ska",         "country", "shanson",
              "estrada", "romance",  "soundtrack",  "videogame"};
          QJsonArray flat;
          const QJsonArray entries = doc.array();
          for (const QJsonValue& entry : entries) {
            const QJsonObject st = entry.toObject().value("station").toObject();
            if (st.isEmpty()) continue;
            const QJsonObject idObj = st.value("id").toObject();
            const QString type = idObj.value("type").toString();
            const QString tag = idObj.value("tag").toString();
            if (type == "personal" || (type == "genre" && kMainGenres.contains(tag)))
              flat.append(st);
          }
          out = QJsonDocument(QJsonObject{{"items", flat}});
        }
        cb(ok, out, err);
      });
}

void YandexMusicApiClient::Search(const QString& query, int page, int pageSize,
                                  Callback cb) {
  QUrl url(QString("%1%2/search").arg(kApiBase, kApiV1));
  QUrlQuery q;
  q.addQueryItem("text", query);
  // API Яндекса /search принимает ОДИН тип за раз; несколько значений через
  // запятую (track,artist,album) сервер отклоняет HTTP 400. Ищем только треки,
  // они и есть единственный источник результатов в UI поиска песен.
  q.addQueryItem("type", "track");
  q.addQueryItem("page", QString::number(qMax(0, page)));
  q.addQueryItem("pageSize", QString::number(pageSize > 0 ? pageSize : 50));
  url.setQuery(q);
  Request(url, nullptr, cb);
}

/* Получение прямого URL потока. Официальный API использует два шага:
   1) GET /tracks/{id}/download-info -> массив вариантов с полями
      "codec"/"bitrateInKbps"/"downloadInfoUrl".
   2) GET downloadInfoUrl -> XML c <host>, <path>, <ts>, <s>; итоговый поток
      собирается как https://<host>/get-mp3/<md5>/<ts><path>, где
      md5 = MD5("XGRlBW9FXlekgbPrRHuSiA" + path[1:] + s). Без корректного
      подписанного URL сервер отвечает 401/410. */
void YandexMusicApiClient::GetStreamUrl(long trackId, const QString& format,
                                        int max_bitrate_kbps, Callback cb) {
  Request(
      QUrl(QString("%1/tracks/%2/download-info").arg(kApiBase).arg(trackId)),
      nullptr,
      [this, cb, format, max_bitrate_kbps](bool ok, const QJsonDocument& doc,
                                           const QString& err) {
        if (!ok) {
          cb(false, QJsonDocument(), err);
          return;
        }
        // result — массив вариантов: {"codec","bitrateInKbps","downloadInfoUrl"}
        const QJsonArray variants = doc.array();
        QJsonObject best;
        for (const QJsonValue& v : variants) {
          const QJsonObject o = v.toObject();
          if (o.value("downloadInfoUrl").toString().isEmpty()) continue;
          if (!format.isEmpty() &&
              o.value("codec").toString().compare(format, Qt::CaseInsensitive) !=
                  0)
            continue;
          const int bitrate = o.value("bitrateInKbps").toInt();
          // При запрошенном max_bitrate берём вариант с битрейтом не выше
          // запрошенного (наиболее близкий снизу), иначе — ближайший.
          if (max_bitrate_kbps > 0 && bitrate > max_bitrate_kbps) continue;
          if (best.isEmpty() || bitrate > best.value("bitrateInKbps").toInt()) {
            best = o;
          }
        }
        // Если фильтр по формату не дал результатов — берём любой лучший.
        if (best.isEmpty()) {
          for (const QJsonValue& v : variants) {
            const QJsonObject o = v.toObject();
            if (o.value("downloadInfoUrl").toString().isEmpty()) continue;
            if (best.isEmpty() ||
                o.value("bitrateInKbps").toInt() >
                    best.value("bitrateInKbps").toInt()) {
              best = o;
            }
          }
        }
        if (best.isEmpty()) {
          cb(false, QJsonDocument(), "No download info available");
          return;
        }

        // Второй шаг: резолвим XML c <host>/<path> через downloadInfoUrl.
        QUrl infoUrl(best.value("downloadInfoUrl").toString());
        QNetworkRequest request(infoUrl);
        if (!token_.isEmpty()) {
          request.setRawHeader("Authorization", ("OAuth " + token_).toUtf8());
        }
        request.setRawHeader("User-Agent",
                             "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                             "AppleWebKit/537.36 (KHTML, like Gecko) "
                             "Chrome/124.0.0.0 Safari/537.36");
        QNetworkReply* reply = network_->get(request);
        connect(reply, &QNetworkReply::finished, this,
                [this, cb, reply, best]() {
                  reply->deleteLater();
                  const QByteArray data = reply->readAll();
                  if (reply->error() != QNetworkReply::NoError) {
                    cb(false, QJsonDocument(),
                       QString("Download info failed: %1")
                           .arg(reply->errorString()));
                    return;
                  }

                  QString host, path, ts, s;
                  QXmlStreamReader xml(data);
                  while (!xml.atEnd()) {
                    xml.readNext();
                    if (xml.isStartElement()) {
                      const QString n = xml.name().toString();
                      if (n == "host")
                        host = xml.readElementText().trimmed();
                      else if (n == "path")
                        path = xml.readElementText().trimmed();
                      else if (n == "ts")
                        ts = xml.readElementText().trimmed();
                      else if (n == "s")
                        s = xml.readElementText().trimmed();
                    }
                  }
                  if (host.isEmpty() || path.isEmpty() || ts.isEmpty() ||
                      s.isEmpty()) {
                    cb(false, QJsonDocument(),
                       "Malformed download-info XML");
                    return;
                  }
                  // Подписанный URL потока: md5 = MD5(salt + path[1:] + s).
                  const QString digestInput =
                      QStringLiteral("XGRlBW9FXlekgbPrRHuSiA") + path.mid(1) +
                      s;
                  const QByteArray hash =
                      QCryptographicHash::hash(digestInput.toUtf8(),
                                               QCryptographicHash::Md5)
                          .toHex();
                  QString url = QString("https://%1/get-mp3/%2/%3%4")
                                    .arg(host, QString::fromLatin1(hash), ts,
                                         path);
                  url.replace("&amp;", "&");
                  cb(true,
                     QJsonDocument(QJsonObject{
                         {"url", url},
                         {"bitrate", best.value("bitrateInKbps").toInt()},
                         {"codec", best.value("codec").toString()}}),
                     QString());
                });
      });
}

void YandexMusicApiClient::FetchStreamHeader(const QUrl& url, int maxBytes,
                                             BytesCallback cb) {
  QNetworkRequest request(url);
  request.setRawHeader("Range",
                       QByteArray("bytes=0-") + QByteArray::number(maxBytes - 1));
  if (!token_.isEmpty()) {
    request.setRawHeader("Authorization", ("OAuth " + token_).toUtf8());
  }
  request.setRawHeader("User-Agent",
                       "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                       "AppleWebKit/537.36 (KHTML, like Gecko) "
                       "Chrome/124.0.0.0 Safari/537.36");

  QNetworkReply* reply = network_->get(request);
  connect(reply, &QNetworkReply::finished, this,
          [this, cb, reply]() {
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError) {
              cb(false, QByteArray());
              return;
            }
            cb(true, reply->readAll());
          });
}

void YandexMusicApiClient::GetUserInfo(Callback cb) {
  Request(
      QUrl(QString("%1/account/status").arg(kApiBase)),
      nullptr,
      [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
        if (ok) {
          // result.account.uid (обёртка result снята в Request)
          uid_ = doc.object()
                     .value("account")
                     .toObject()
                     .value("uid")
                     .toVariant()
                     .toLongLong();
        }
        cb(ok, doc, err);
      });
}

void YandexMusicApiClient::GetTrackSupplement(long trackId, Callback cb) {
  Request(
      QUrl(QString("%1/tracks/%2/supplement").arg(kApiBase).arg(trackId)),
      nullptr,
      [this, cb](bool ok, const QJsonDocument& doc, const QString& err) {
        QJsonDocument out;
        if (ok) {
          // С 2026 result.lyrics — объект {id, lyrics, fullLyrics, hasRights,
          // textLanguage, showTranslation}: fullLyrics — полный текст без
          // таймкодов, lyrics — короткий отрывок. Текста нет → 200 без поля
          // lyrics. Старый формат (массив {time, text}) собираем как plain.
          const QJsonValue lyricsVal = doc.object().value(QStringLiteral("lyrics"));
          QString text;
          if (lyricsVal.isObject()) {
            const QJsonObject o = lyricsVal.toObject();
            const QString full = o.value(QStringLiteral("fullLyrics")).toString();
            const QString excerpt = o.value(QStringLiteral("lyrics")).toString();
            // [diag] временно qWarning — сразу сбрасывается на диск.
            qWarning() << "[yandex][diag] supplement: hasRights ="
                       << o.value(QStringLiteral("hasRights")).toBool(true)
                       << "fullLyrics символов =" << full.size()
                       << "отрывок символов =" << excerpt.size();
            if (o.value(QStringLiteral("hasRights")).toBool(true)) {
              text = full;
              if (text.isEmpty())
                text = excerpt;
            }
          } else if (lyricsVal.isArray()) {
            QStringList lines;
            const QJsonArray arr = lyricsVal.toArray();
            for (const QJsonValue& v : arr)
              lines << v.toObject().value(QStringLiteral("text")).toString();
            text = lines.join(QLatin1Char('\n'));
          }
          out = QJsonDocument(QJsonObject{{QStringLiteral("text"), text}});
        }
        cb(ok, out, err);
      });
}

// Тексты: /tracks/{id}/lyrics — синхронные тексты (LyricFind). Требует OAuth и
// HMAC-подпись; 404 «No lyrics found» = у аккаунта нет прав на текст, а не сбой
// подписи. Ответ — TrackLyrics { download_url, lyric_id, ... }, сам текст
// (LRC/TEXT) скачивается отдельным GET по download_url.
void YandexMusicApiClient::GetTrackLyrics(long trackId, bool timed, Callback cb) {
  const auto now = QDateTime::currentSecsSinceEpoch();
  // Подпись проверена на живом API (10/2026, реверс QiYaa#51):
  // base64(hmac_sha256(desktop_key, "<trackId><timestamp>")), секунды, С padding
  // (в отличие от get-file-info последний '=' не отрезается). Заголовок
  // X-Yandex-Music-Client: YandexMusicDesktopAppWindows/5.95.0 обязателен —
  // сервер выбирает ключ проверки по нему. Android-ключ больше не принимается
  // (403 Invalid Sign с любым заголовком), эталонная Python-библиотека отстала.
  QMessageAuthenticationCode mac(QCryptographicHash::Sha256,
                                 QByteArrayLiteral("kzqU4XhfCaY6B6JTHODeq5"));
  const QByteArray message = QByteArray::number(trackId) + QByteArray::number(now);
  mac.addData(message);
  const QByteArray sign = mac.result().toBase64();

  QUrl url(QString("%1/tracks/%2/lyrics").arg(kApiBase).arg(trackId));
  QUrlQuery q;
  q.addQueryItem("format", timed ? "LRC" : "TEXT");
  q.addQueryItem("timeStamp", QByteArray::number(now));
  q.addQueryItem("sign", QString::fromLatin1(sign));
  url.setQuery(q);

  // Делаем GET напрямую (минуя общий Request): контролируем заголовки и видим
  // полный ответ при ошибке (общий Request отбрасывает тело на >=400).
  QNetworkRequest req{ url };
  req.setRawHeader("Accept", "application/json");
  req.setRawHeader("User-Agent",
                   "Yandex-Music-API");
  req.setRawHeader("X-Yandex-Music-Client",
                   "YandexMusicDesktopAppWindows/5.95.0");
  if (!token_.isEmpty())
    req.setRawHeader("Authorization", ("OAuth " + token_).toUtf8());

  QNetworkReply* reply = network_->get(req);
  connect(reply, &QNetworkReply::finished, this,
          [this, reply, cb]() {
            reply->deleteLater();
            const int statusCode =
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QByteArray body = reply->readAll();
            if (reply->error() != QNetworkReply::NoError || statusCode >= 400) {
              qWarning() << "[yandex] /lyrics HTTP" << statusCode
                         << "тело:" << QString::fromUtf8(body).left(300);
              cb(false, QJsonDocument(),
                 QString("HTTP %1: %2")
                     .arg(statusCode)
                     .arg(QString::fromUtf8(body).trimmed()));
              return;
            }
            QJsonDocument doc = QJsonDocument::fromJson(body);
            if (doc.isObject() && doc.object().contains("result"))
              doc = QJsonDocument(doc.object().value("result").toObject());
            const QString downloadUrl =
                doc.object().value(QStringLiteral("download_url")).toString();
            if (downloadUrl.isEmpty()) {
              cb(false, QJsonDocument(),
                 QStringLiteral("lyrics: пусто download_url"));
              return;
            }
            // Сырой GET текста (не JSON). Возвращаем как {"text": "<...>"}.
            QNetworkRequest req2{ QUrl(downloadUrl) };
            if (!token_.isEmpty())
              req2.setRawHeader("Authorization", ("OAuth " + token_).toUtf8());
            req2.setRawHeader("User-Agent",
                              "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                              "AppleWebKit/537.36 (KHTML, like Gecko) "
                              "Chrome/124.0.0.0 Safari/537.36");
            QNetworkReply* reply2 = network_->get(req2);
            connect(reply2, &QNetworkReply::finished, this,
                    [this, reply2, cb]() {
                      reply2->deleteLater();
                      const int statusCode2 = reply2->attribute(
                          QNetworkRequest::HttpStatusCodeAttribute).toInt();
                      if (reply2->error() != QNetworkReply::NoError ||
                          statusCode2 >= 400) {
                        cb(false, QJsonDocument(),
                           QString("lyrics download: %1 (HTTP %2)")
                               .arg(reply2->errorString()).arg(statusCode2));
                        return;
                      }
                      const QString text =
                          QString::fromUtf8(reply2->readAll());
                      cb(true, QJsonDocument(
                                   QJsonObject{{QStringLiteral("text"), text}}),
                         QString());
                    });
          });
}

void YandexMusicApiClient::ExchangeCodeForToken(const QString& clientId,
                                                const QString& code,
                                                const QString& redirectUri,
                                                Callback cb) {
  QUrl url(kOAuthUrl);
  QUrlQuery q;
  q.addQueryItem("client_id", clientId.isEmpty() ? kClientId : clientId);
  q.addQueryItem("redirect_uri",
                 redirectUri.isEmpty() ? kRedirectUri : redirectUri);
  q.addQueryItem("code", code);
  q.addQueryItem("grant_type", "authorization_code");
  q.addQueryItem("format", "json");
  QByteArray body = q.toString(QUrl::FullyEncoded).toUtf8();
  Request(url, &body, cb);
}

void YandexMusicApiClient::RefreshToken(const QString& clientId,
                                        const QString& refreshToken,
                                        Callback cb) {
  QUrl url(kOAuthUrl);
  QUrlQuery q;
  q.addQueryItem("client_id", clientId.isEmpty() ? kClientId : clientId);
  q.addQueryItem("refresh_token", refreshToken);
  q.addQueryItem("grant_type", "refresh_token");
  q.addQueryItem("format", "json");
  QByteArray body = q.toString(QUrl::FullyEncoded).toUtf8();
  Request(url, &body, cb);
}
