// SPDX-License-Identifier: Apache-2.0
// Yandex Music plugin for QueMusic — нативный источник музыки (sourceIndex 3).
#include "yandexmusicplugin.h"

#include "LyricsFallback.h"

#include <QDebug>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSettings>
#include <QUrl>
#include <QVariantList>
#include <QVector>

#include <algorithm>
#include <functional>

namespace {

// Один трек -> унифицированная QVariantMap (совместимо с ApiCommon::song()).
QVariantMap trackToJson(const YmTrack& t) {
  QVariantMap m;
  m.insert(QStringLiteral("title"), t.name);
  m.insert(QStringLiteral("artist"), t.artist);
  m.insert(QStringLiteral("cover"), t.cover_url);
  const QString id = QString::number(t.id);
  m.insert(QStringLiteral("hash"), id);
  m.insert(QStringLiteral("hashhq"), id);
  m.insert(QStringLiteral("hashsq"), id);
  // Нет явного paytype: недоступный для стриминга трек = требует подписку.
  m.insert(QStringLiteral("paytype"), t.available ? 0 : 3);
  m.insert(QStringLiteral("duration"), t.duration_ms / 1000); // секунды
  m.insert(QStringLiteral("album"), t.album);
  m.insert(QStringLiteral("playcount"), 0);
  return m;
}

}  // namespace

YandexMusicPlugin::YandexMusicPlugin(QObject* parent)
    : IMusicSourcePlugin(parent), m_nam(new QNetworkAccessManager(this)) {} 

QString YandexMusicPlugin::authState() const {
  if (hasAuth())
    return QStringLiteral("ready:%1").arg(m_uid);
  return QStringLiteral("none");
}

bool YandexMusicPlugin::hasAuth() const {
  return !m_token.isEmpty() && m_uid > 0;
}

void YandexMusicPlugin::loadSettings() {
  QSettings settings;
  m_token = settings.value(QStringLiteral("Plugins/yandex-music/token")).toString();
  client_.SetToken(m_token);
  if (!m_token.isEmpty())
    validateToken();
}

QString YandexMusicPlugin::getOAuthUrl() const {
  // Отправляем БЕЗ redirect_uri: он не зарегистрирован у этого client_id,
  // и Яндекс отклоняет его (400). Без redirect_uri токен приходит в адресной
  // строке (фрагмент #access_token=...), как в ClementinePlus.
  return QStringLiteral("%1?client_id=%2&response_type=token")
      .arg(YandexMusicApiClient::kAccountBase, YandexMusicApiClient::kClientId);
}

void YandexMusicPlugin::setToken(const QString& token) {
  m_token = token.trimmed();
  client_.SetToken(m_token);
  QSettings settings;
  if (m_token.isEmpty()) {
    settings.remove(QStringLiteral("Plugins/yandex-music/token"));
    m_uid = 0;
    emit authStateChanged();
    return;
  }
  settings.setValue(QStringLiteral("Plugins/yandex-music/token"), m_token);
  validateToken();
}

void YandexMusicPlugin::logout() {
  m_token.clear();
  m_uid = 0;
  client_.SetToken(QString());
  QSettings settings;
  settings.remove(QStringLiteral("Plugins/yandex-music/token"));
  emit authStateChanged();
}

void YandexMusicPlugin::validateToken() {
  if (m_validating)
    return;
  m_validating = true;
  client_.GetUserInfo([this](bool ok, const QJsonDocument& doc, const QString&) {
    Q_UNUSED(doc);
    m_validating = false;
    if (ok) {
      m_uid = client_.uid();
      emit authStateChanged();
    } else {
      // Токен невалиден — сбрасываем, чтобы UI показал «Войти».
      m_uid = 0;
      emit authStateChanged();
    }
  });
}

long YandexMusicPlugin::parseTrackId(const QString& hash) const {
  return hash.toLongLong();
}

void YandexMusicPlugin::fetchTrackInfo(long trackId,
                                       const std::function<void(const QVariantMap&)>& cb) {
  client_.GetTracksByIds({trackId}, [cb](bool ok, const QJsonDocument& doc, const QString&) {
    QVariantMap info;
    if (!ok)
      return cb(info);
    QList<YmTrack> tracks = ym_json::ParseTracks(doc.object().value(QStringLiteral("items")));
    if (tracks.isEmpty())
      return cb(info);
    const YmTrack& t = tracks.first();
    info.insert(QStringLiteral("songName"), t.name);
    info.insert(QStringLiteral("author_name"), t.artist);
    info.insert(QStringLiteral("album_img"), t.cover_url);
    info.insert(QStringLiteral("timeLength"), t.duration_ms / 1000); // секунды
    // Метаданные трека для окна «Информация о треке» (альбом/дата/длительность)
    info.insert(QStringLiteral("album"), t.album);
    if (t.year > 0)
      info.insert(QStringLiteral("date"), QString::number(t.year));
    cb(info);
  });
}

void YandexMusicPlugin::searchSongs(const QString& keyword, int type, int page,
                                    int pageSize) {
  Q_UNUSED(type);
  client_.Search(keyword, page, pageSize,
                 [this](bool ok, const QJsonDocument& doc, const QString& err) {
                   QVariantList items;
                   if (!ok) {
                     qWarning() << "[yandex] поиск не удался:" << err;
                     emit resultReady(QStringLiteral("searchSongs"),
                                      QVariantMap{{QStringLiteral("error"), 1}},
                                      sourceIndex());
                     return;
                   }
                   // /search возвращает {"tracks":{"items"|"results":[...]}, ...}
                   const QJsonObject obj = doc.object();
                   const QJsonValue tracksVal = obj.value(QStringLiteral("tracks"));
                   QList<YmTrack> tracks = ym_json::ParseTracks(tracksVal);
                   for (const YmTrack& t : tracks) {
                     if (t.id <= 0)
                       continue;
                     items.append(trackToJson(t));
                   }
                   qInfo() << "[yandex] поиск: треков найдено =" << items.size();
                   emit resultReady(QStringLiteral("searchSongs"),
                                    QVariantMap{{QStringLiteral("info"), items}},
                                    sourceIndex());
                 });
}

// Категории жанров меню «Обзор плейлистов» (плашка «Обзор плейлистов»).
// Идём через /genres и отбираем жанры с showInMenu==true.
void YandexMusicPlugin::getHotPlaylistMenu(int type) {
  Q_UNUSED(type);
  const int source = sourceIndex();
  client_.GetGenres([this, source](bool ok, const QJsonDocument& doc,
                                   const QString& err) {
    QVariantList items;
    if (!ok) {
      qWarning() << "[yandex] категории жанров не получены:" << err;
      emit resultReady(QStringLiteral("getHotPlaylistMenu"),
                       QVariantMap{{QStringLiteral("error"), 1}}, source);
      return;
    }
    const QJsonArray genres = doc.array();
    for (const QJsonValue& v : genres) {
      if (!v.isObject())
        continue;
      const QJsonObject g = v.toObject();
      // Только те, что показываются в меню (showInMenu true по умолчанию).
      if (!g.value("showInMenu").toBool(true))
        continue;
      items.append(genreToJson(g));
    }
    qInfo() << "[yandex] категорий меню =" << items.size();
    emit resultReady(QStringLiteral("getHotPlaylistMenu"),
                     QVariantMap{{QStringLiteral("info"), items}}, source);
  });
}

// Категории для getPlaylistMenu (не используется на HomePage, оставляем как
// синоним getHotPlaylistMenu — категории жанров).
void YandexMusicPlugin::getPlaylistMenu(int type) {
  getHotPlaylistMenu(type);
}

// Популярные плейлисты главной (плашка «популярные плейлисты»).
// Идём через /landing3?blocks=playlists,new-playlists и собираем блоки
// плейлистов из blocks[].entities[].data (объекты Playlist).
void YandexMusicPlugin::getHotPlaylists(int page, int pageSize) {
  Q_UNUSED(page);
  Q_UNUSED(pageSize);
  const int source = sourceIndex();
  client_.GetLanding(
      QStringLiteral("personalplaylists,new-playlists,playlists"),
      [this, source](bool ok, const QJsonDocument& doc, const QString& err) {
        QVariantList items;
        if (!ok) {
          qWarning() << "[yandex] популярные плейлисты не получены:" << err;
          emit resultReady(QStringLiteral("getHotPlaylists"),
                           QVariantMap{{QStringLiteral("error"), 1}}, source);
          return;
        }
        // result → blocks[].entities[].data (Playlist)
        const QJsonArray blocks =
            doc.object().value("blocks").toArray();
        for (const QJsonValue& bv : blocks) {
          if (!bv.isObject())
            continue;
          const QJsonArray entities = bv.toObject().value("entities").toArray();
          for (const QJsonValue& ev : entities) {
            if (!ev.isObject())
              continue;
            const QJsonObject data = ev.toObject().value("data").toObject();
            if (data.isEmpty())
              continue;
            // Из data извлекаем сам плейлист (GeneratedPlaylist содержит
            // p.data с полями Playlist; для new-playlists data — сам плейлист).
            QJsonObject playlistObj = data;
            const QJsonObject inner = data.value("data").toObject();
            if (!inner.isEmpty())
              playlistObj = inner;
            const YmPlaylist p = YmPlaylist::FromJson(playlistObj);
            if (p.id <= 0)
              continue;
            items.append(playlistToJson(p));
          }
        }
        qInfo() << "[yandex] популярных плейлистов =" << items.size();
        emit resultReady(QStringLiteral("getHotPlaylists"),
                         QVariantMap{{QStringLiteral("info"), items}}, source);
      });
}

// Плейлисты выбранной категории (тега). /tags/{tagId}/playlist-ids даёт
// только пары {uid,kind} — их надо догрузить полными данными (/playlists/list).
void YandexMusicPlugin::getMusicPlaylists(const QString& tagid, int page,
                                          int pageSize) {
  Q_UNUSED(page);
  Q_UNUSED(pageSize);
  const int source = sourceIndex();
  client_.GetTagPlaylistIds(
      tagid, [this, source](bool ok, const QJsonDocument& doc,
                            const QString& err) {
        if (!ok) {
          qWarning() << "[yandex] плейлисты тега не получены:" << err;
          emit resultReady(QStringLiteral("getMusicPlaylists"),
                           QVariantMap{{QStringLiteral("error"), 1}}, source);
          return;
        }
        // doc: {ids: [{uid, kind}]} — только идентификаторы. Догружаем
        // каждый полными данными через GET /users/{uid}/playlists/{kind}.
        const QJsonArray ids = doc.object().value("ids").toArray();
        if (ids.isEmpty()) {
          emit resultReady(QStringLiteral("getMusicPlaylists"),
                           QVariantMap{{QStringLiteral("info"), QVariantList()}},
                           source);
          return;
        }
        struct Ctx {
          int pending;
          QVariantList items;
        };
        Ctx* ctx = new Ctx{static_cast<int>(ids.size()), QVariantList()};
        for (const QJsonValue& v : ids) {
          if (!v.isObject()) {
            --ctx->pending;
            if (ctx->pending == 0) {
              emit resultReady(QStringLiteral("getMusicPlaylists"),
                               QVariantMap{{QStringLiteral("info"),
                                            ctx->items}},
                               source);
              delete ctx;
            }
            continue;
          }
          const QJsonObject o = v.toObject();
          const long uid = o.value("uid").toVariant().toLongLong();
          const long kind = o.value("kind").toVariant().toLongLong();
          if (uid <= 0 || kind <= 0) {
            if (--ctx->pending == 0) {
              emit resultReady(QStringLiteral("getMusicPlaylists"),
                               QVariantMap{{QStringLiteral("info"),
                                            ctx->items}},
                               source);
              delete ctx;
            }
            continue;
          }
          // Забираем полные данные плейлиста (owner, title, cover, trackCount).
          client_.GetPlaylist(
              uid, kind, [this, source, ctx](
                             bool okP, const QJsonDocument& pdoc, const QString&) {
                if (okP) {
                  const YmPlaylist p = YmPlaylist::FromJson(pdoc.object());
                  if (p.id > 0)
                    ctx->items.append(playlistToJson(p));
                }
                if (--ctx->pending == 0) {
                  emit resultReady(QStringLiteral("getMusicPlaylists"),
                                   QVariantMap{{QStringLiteral("info"),
                                                ctx->items}},
                                   source);
                  delete ctx;
                }
              });
        }
      });
}

// Треки плейлиста (открытие плейлиста из карточки/списка).
// hash = "uid:kind".
void YandexMusicPlugin::getPlaylistSongs(const QString& listid, int page,
                                         int pageSize) {
  Q_UNUSED(page);
  Q_UNUSED(pageSize);
  long uid = 0, kind = 0;
  if (!parsePlaylistRef(listid, uid, kind)) {
    qWarning() << "[yandex] некорректный ref плейлиста:" << listid;
    emit resultReady(QStringLiteral("getPlaylistSongs"),
                     QVariantMap{{QStringLiteral("error"), 1}}, sourceIndex());
    return;
  }
  const int source = sourceIndex();
  client_.GetPlaylistSongs(uid, kind,
                           [this, source](bool ok, const QJsonDocument& doc,
                                          const QString& err) {
                             QVariantList items;
                             if (!ok) {
                               qWarning() << "[yandex] треки плейлиста не "
                                             "получены:"
                                          << err;
                               emit resultReady(QStringLiteral("getPlaylistSongs"),
                                                QVariantMap{
                                                    {QStringLiteral("error"), 1}},
                                                source);
                               return;
                             }
                             // doc → {items: [Track, ...]}
                             const QList<YmTrack> tracks =
                                 ym_json::ParseTracks(doc.object().value("items"));
                             for (const YmTrack& t : tracks) {
                               if (t.id <= 0)
                                 continue;
                               items.append(trackToJson(t));
                             }
                             qInfo() << "[yandex] треков плейлиста ="
                                     << items.size();
                             emit resultReady(QStringLiteral("getPlaylistSongs"),
                                              QVariantMap{
                                                  {QStringLiteral("info"), items}},
                                              source);
                           });
}

// Ежедневные рекомендации (плашка «Ежедневные рекомендации»).
// Идём через /feed и берём треки первого персонального плейлиста
// (generatedPlaylists[].data.tracks). /feed часто отдаёт треки только
// идентификаторами (rich-tracks выключены), поэтому полные данные
// (название/исполнитель) догружаем через /tracks по id. Требует авторизации.
void YandexMusicPlugin::getPersonalRadar(int page, int pageSize) {
  Q_UNUSED(page);
  Q_UNUSED(pageSize);
  const int source = sourceIndex();
  client_.GetFeed([this, source](bool ok, const QJsonDocument& doc,
                                 const QString& err) {
    if (!ok) {
      qWarning() << "[yandex] персональные рекомендации не получены:" << err;
      emit resultReady(QStringLiteral("getPersonalRadar"),
                       QVariantMap{{QStringLiteral("error"), 1}}, source);
      return;
    }
    // doc → {generatedPlaylists: [{data: Playlist, ...}]}
    const QJsonArray gens = doc.object().value("generatedPlaylists").toArray();
    QList<long> ids;
    // Часть треков может прийти полными — берём сразу, остальные догружаем.
    for (const QJsonValue& gv : gens) {
      if (!gv.isObject())
        continue;
      const QJsonObject data = gv.toObject().value("data").toObject();
      if (data.isEmpty())
        continue;
      const QJsonArray tracksArr = data.value("tracks").toArray();
      for (const QJsonValue& tv : tracksArr) {
        if (!tv.isObject())
          continue;
        const QJsonObject o = tv.toObject();
        // Элемент — либо TrackItem {track: {...}}, либо полный Track.
        QJsonObject trackObj = o.value("track").toObject();
        const long id = trackObj.isEmpty()
                            ? o.value("id").toVariant().toLongLong()
                            : trackObj.value("id").toVariant().toLongLong();
        if (id > 0)
          ids.append(id);
      }
      // Достаточно первого микса.
      if (!ids.isEmpty())
        break;
    }
    if (ids.isEmpty()) {
      qInfo() << "[yandex] рекомендаций (ежедневный микс) = 0";
      emit resultReady(QStringLiteral("getPersonalRadar"),
                       QVariantMap{{QStringLiteral("info"), QVariantList()}},
                       source);
      return;
    }
    // Догружаем полные данные треков.
    client_.GetTracksByIds(
        ids, [this, source](bool okT, const QJsonDocument& tdoc,
                            const QString& terr) {
          QVariantList items;
          if (!okT) {
            qWarning() << "[yandex] догрузка треков рекомендаций не удалась:"
                       << terr;
            emit resultReady(QStringLiteral("getPersonalRadar"),
                             QVariantMap{{QStringLiteral("info"), items}},
                             source);
            return;
          }
          const QList<YmTrack> tracks =
              ym_json::ParseTracks(tdoc.object().value("items"));
          for (const YmTrack& t : tracks) {
            if (t.id <= 0)
              continue;
            items.append(trackToJson(t));
          }
          qInfo() << "[yandex] рекомендаций (ежедневный микс) ="
                  << items.size();
          emit resultReady(QStringLiteral("getPersonalRadar"),
                           QVariantMap{{QStringLiteral("info"), items}}, source);
        });
  });
}

void YandexMusicPlugin::getMyWave(int page, int pageSize) {
  // «Моя волна» — персональный поток пользователя (роторная станция
  // user:onyourwave). Требует авторизации; без входа API вернёт ошибку.
  Q_UNUSED(page);
  Q_UNUSED(pageSize);
  const int source = sourceIndex();
  client_.GetMyWave([this, source](bool ok, const QJsonDocument& doc,
                                   const QString& err) {
    QVariantList items;
    if (!ok) {
      qWarning() << "[yandex] моя волна не получена:" << err;
      emit resultReady(QStringLiteral("getMyWave"),
                       QVariantMap{{QStringLiteral("error"), 1}}, source);
      return;
    }
    // Клиент уже распрямил result.sequence[] в items: [{Track}, ...].
    const QList<YmTrack> tracks =
        ym_json::ParseTracks(doc.object().value("items"));
    for (const YmTrack& t : tracks) {
      if (t.id <= 0)
        continue;
      items.append(trackToJson(t));
    }
    qInfo() << "[yandex] моя волна =" << items.size();
    emit resultReady(QStringLiteral("getMyWave"),
                     QVariantMap{{QStringLiteral("info"), items}}, source);
  });
}

// «Коллекция» — плейлисты пользователя (GET /users/{uid}/playlists/list).
// Требует авторизации; uid берётся из validated /account/status.
void YandexMusicPlugin::getUserPlaylists(int page, int pageSize) {
  Q_UNUSED(page);
  Q_UNUSED(pageSize);
  const int source = sourceIndex();
  if (client_.uid() <= 0) {
    qWarning() << "[yandex] коллекция: нет uid (не авторизован)";
    emit resultReady(QStringLiteral("getUserPlaylists"),
                     QVariantMap{{QStringLiteral("error"), 1}}, source);
    return;
  }
  client_.GetPlaylists(20, 0, [this, source](bool ok, const QJsonDocument& doc,
                                             const QString& err) {
    QVariantList items;
    if (!ok) {
      qWarning() << "[yandex] коллекция не получена:" << err;
      emit resultReady(QStringLiteral("getUserPlaylists"),
                       QVariantMap{{QStringLiteral("error"), 1}}, source);
      return;
    }
    // Клиент уже обернул result (массив плейлистов) в {items: [...]}.
    const QList<YmPlaylist> playlists =
        ym_json::ParsePlaylists(doc.object().value("items"));
    for (const YmPlaylist& p : playlists) {
      if (p.id <= 0)
        continue;
      items.append(playlistToJson(p));
    }
    // «Мне нравится» — виртуальный плейлист лайков (не входит в playlists/list,
    // т.к. у пользователя kind имеет вид "lk.<uuid>"). Добавляем его первой
    // карточкой с маркером hash="liked"; клик по нему грузит лайкнутые треки.
    QVariantMap liked;
    liked.insert(QStringLiteral("title"), QStringLiteral("Мне нравится"));
    liked.insert(QStringLiteral("hash"), QStringLiteral("liked"));
    liked.insert(QStringLiteral("album"),
                 QStringLiteral("Песни, отмеченные значком «Нравится»"));
    liked.insert(QStringLiteral("cover"), QString());
    liked.insert(QStringLiteral("playcount"), 0);
    liked.insert(QStringLiteral("duration"), 0);
    liked.insert(QStringLiteral("paytype"), 0);
    items.prepend(liked);
    qInfo() << "[yandex] коллекция плейлистов =" << items.size();
    emit resultReady(QStringLiteral("getUserPlaylists"),
                     QVariantMap{{QStringLiteral("info"), items}}, source);
  });
}

// «Мне нравится» — список лайкнутых треков пользователя
// (GET /users/{uid}/likes/tracks, затем догрузка полных по id). Требует входа.
void YandexMusicPlugin::getLikedSongs(int page, int pageSize) {
  Q_UNUSED(page);
  Q_UNUSED(pageSize);
  const int source = sourceIndex();
  if (client_.uid() <= 0) {
    qWarning() << "[yandex] мне нравится: нет uid (не авторизован)";
    emit resultReady(QStringLiteral("getLikedSongs"),
                     QVariantMap{{QStringLiteral("error"), 1}}, source);
    return;
  }
  client_.GetLikedTracks(1000, 0, [this, source](bool ok,
                                                 const QJsonDocument& doc,
                                                 const QString& err) {
    if (!ok) {
      qWarning() << "[yandex] лайкнутые треки не получены:" << err;
      emit resultReady(QStringLiteral("getLikedSongs"),
                       QVariantMap{{QStringLiteral("error"), 1}}, source);
      return;
    }
    // Клиент уже вытащил result.library.tracks в items (массив {id, albumId, timestamp}).
    // Сортируем по времени лайка по убыванию: последний лайкнутый трек — первым.
    QVector<QPair<long,long>> idTs;   // (trackId, timestamp)
    const QJsonArray arr = doc.object().value("items").toArray();
    for (const QJsonValue& v : arr) {
      const QJsonObject o = v.toObject();
      const long id = o.value("id").toVariant().toLongLong();
      if (id <= 0)
        continue;
      const long ts = o.value("timestamp").toVariant().toLongLong();
      idTs.append(qMakePair(id, ts));
    }
    if (idTs.isEmpty()) {
      qInfo() << "[yandex] лайкнутых треков = 0";
      emit resultReady(QStringLiteral("getLikedSongs"),
                       QVariantMap{{QStringLiteral("info"), QVariantList()}},
                       source);
      return;
    }
    std::sort(idTs.begin(), idTs.end(),
              [](const QPair<long,long>& a, const QPair<long,long>& b) {
                return a.second > b.second;   // новее лайк → выше
              });
    // Догружаем полные данные треков по id. У пользователя могут быть сотни
    // лайков, а /tracks отдаёт HTTP 431 (слишком длинный URL), если склеить
    // все id в один запрос → грузим порциями по 100 и агрегируем.
    struct Ctx {
      int pending;                          // сколько чанков осталось
      QHash<long, QVariantMap> byId;        // id → карточка трека
    };
    constexpr int kChunk = 100;
    Ctx* ctx = new Ctx{0, QHash<long, QVariantMap>()};
    const int chunkCount = (idTs.size() + kChunk - 1) / kChunk;
    ctx->pending = chunkCount;
    // Финализация: выстраиваем карточки в порядке отсортированного idTs и отдаём.
    auto finish = [this, source, ctx, idTs]() {
      QVariantList items;
      items.reserve(idTs.size());
      for (const QPair<long,long>& p : idTs) {
        auto it = ctx->byId.constFind(p.first);
        if (it != ctx->byId.constEnd())
          items.append(it.value());
      }
      qInfo() << "[yandex] лайкнутых треков =" << items.size();
      emit resultReady(QStringLiteral("getLikedSongs"),
                       QVariantMap{{QStringLiteral("info"), items}}, source);
      delete ctx;
    };
    auto fetchChunk = [this, source, ctx, idTs, finish](int chunkIdx) {
      QList<long> chunk;
      const int start = chunkIdx * kChunk;
      const int end = qMin(start + kChunk, idTs.size());
      for (int i = start; i < end; ++i)
        chunk.append(idTs.at(i).first);
      client_.GetTracksByIds(chunk, [this, source, ctx, finish](
                                        bool okT, const QJsonDocument& tdoc,
                                        const QString& terr) {
        if (okT) {
          const QList<YmTrack> tracks =
              ym_json::ParseTracks(tdoc.object().value("items"));
          for (const YmTrack& t : tracks) {
            if (t.id <= 0)
              continue;
            ctx->byId.insert(t.id, trackToJson(t));
          }
        } else {
          qWarning() << "[yandex] догрузка чанка лайков не удалась:" << terr;
        }
        if (--ctx->pending == 0)
          finish();
      });
    };
    // Запускаем все чанки параллельно.
    for (int i = 0; i < chunkCount; ++i)
      fetchChunk(i);
  });
}

// Онлайн-лайк/дизлайк трека: POST /users/{uid}/likes/tracks/add|remove.
// hash — trackId источника. Результат зеркалится в resultReady("setLike").
void YandexMusicPlugin::setLike(const QString& hash, bool like) {
  const long trackId = parseTrackId(hash);
  const int source = sourceIndex();
  if (trackId <= 0 || client_.uid() <= 0) {
    qWarning() << "[yandex] лайк: нет trackId или uid" << hash;
    emit resultReady(QStringLiteral("setLike"),
                     QVariantMap{{QStringLiteral("error"), 1},
                                 {QStringLiteral("id"), hash},
                                 {QStringLiteral("like"), like}},
                     source);
    return;
  }
  auto done = [this, source, hash, trackId, like](bool ok, const QString& err) {
    qInfo() << "[yandex] лайк" << trackId << (like ? "вкл" : "выкл")
            << (ok ? "ok" : QString("ошибка: %1").arg(err));
    emit resultReady(QStringLiteral("setLike"),
                     QVariantMap{{QStringLiteral("ok"), ok ? 1 : 0},
                                 {QStringLiteral("error"), ok ? 0 : 1},
                                 {QStringLiteral("id"), hash},
                                 {QStringLiteral("like"), like}},
                     source);
  };
  auto cb = [done](bool ok, const QJsonDocument&, const QString& err) {
    done(ok, err);
  };
  if (like)
    client_.AddLikedTrack(trackId, cb);
  else
    client_.RemoveLikedTrack(trackId, cb);
}

void YandexMusicPlugin::getMusicInfo(const QString& hash, int type) {
  const long trackId = parseTrackId(hash);
  if (trackId <= 0) {
    emit resultReady(QStringLiteral("getMusicInfo"),
                     QVariantMap{{QStringLiteral("error"), 1},
                                 {QStringLiteral("errReason"), QStringLiteral("unavailable")}},
                     sourceIndex());
    return;
  }

  struct Ctx {
    bool urlDone = false;
    bool infoDone = false;
    QUrl url;
    QString streamError;
    QVariantMap info;
  };
  auto* ctx = new Ctx;
  const int source = sourceIndex();

  auto finish = [this, ctx, type, source, hash]() {
    if (!ctx->urlDone || !ctx->infoDone)
      return;
    QVariantMap d = ctx->info;
    if (ctx->url.isEmpty()) {
      // Нет играбельного URL: помечаем ошибкой, хост покажет причину.
      d.insert(QStringLiteral("error"), 1);
      d.insert(QStringLiteral("errReason"),
               ctx->streamError.isEmpty() ? QStringLiteral("vip")
                                          : QStringLiteral("network"));
      d.insert(QStringLiteral("hash"), hash);
      d.insert(QStringLiteral("type"), type);
      emit resultReady(QStringLiteral("getMusicInfo"), d, source);
      delete ctx;
      return;
    }
    d.insert(QStringLiteral("url"), ctx->url.toString());
    d.insert(QStringLiteral("hash"), hash);
    d.insert(QStringLiteral("type"), type);
    // CDN полной версии трека требует авторизацию (анонимно доступен только
    // предпросмотр). Прокидываем токен в плеер через заголовок Authorization —
    // иначе /get-mp3/ отвечает I/O error (401/403).
    if (!m_token.isEmpty()) {
      QVariantMap headers;
      headers.insert(QStringLiteral("Authorization"),
                     QStringLiteral("OAuth ") + m_token);
      headers.insert(QStringLiteral("User-Agent"),
                     QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
                                    "AppleWebKit/537.36 (KHTML, like Gecko) "
                                    "Chrome/124.0.0.0 Safari/537.36"));
      d.insert(QStringLiteral("headers"), headers);
    }
    // Имя файла для скачивания: имя трека + расширение стрима.
    if (type == 1) {
      QString ext = QFileInfo(ctx->url.path()).suffix();
      if (ext.isEmpty()) ext = QStringLiteral("mp3");
      const QString base = d.value(QStringLiteral("songName")).toString();
      const QString artist = d.value(QStringLiteral("author_name")).toString();
      const QString name = artist.isEmpty() ? base : (base + QStringLiteral(" - ") + artist);
      d.insert(QStringLiteral("fileName"), name + QStringLiteral(".") + ext);
    }
    emit resultReady(QStringLiteral("getMusicInfo"), d, source);
    delete ctx;
  };

  client_.GetStreamUrl(trackId, QString(), 0,
                       [this, ctx, finish](bool ok, const QJsonDocument& doc, const QString& err) {
                         if (ok) {
                           const QJsonObject o = doc.object();
                           ctx->url = o.value(QStringLiteral("url")).toString();
                           // Реальные формат/битрейт потока из download-info
                           // (MP3/AAC/FLAC — зависит от трека и тарифа).
                           const int br = o.value(QStringLiteral("bitrate")).toInt();
                           if (br > 0)
                             ctx->info.insert(QStringLiteral("bitrate"), br);
                           const QString codec = o.value(QStringLiteral("codec")).toString();
                           if (!codec.isEmpty())
                             ctx->info.insert(QStringLiteral("format"), codec.toUpper());
                         } else
                           ctx->streamError = err;
                         qInfo() << "[yandex] getMusicInfo stream: ok =" << ok
                                 << "| url empty =" << ctx->url.isEmpty()
                                 << "| err =" << (ok ? QString() : err);
                         ctx->urlDone = true;
                         finish();
                       });
  fetchTrackInfo(trackId, [ctx, finish](const QVariantMap& info) {
    ctx->info = info;
    ctx->infoDone = true;
    finish();
  });
}

void YandexMusicPlugin::getLyricInfo(const QString& hash, int duration) {
  const long trackId = parseTrackId(hash);
  const int source = sourceIndex();
  if (trackId <= 0) {
    emit resultReady(QStringLiteral("getLyricInfo"),
                     QVariantMap{{QStringLiteral("hash"), hash},
                                 {QStringLiteral("error"), 1}},
                     source);
    return;
  }
  // Цепочка источников текста (приоритет — синхронные тексты):
  //   1) /lyrics LRC — синхронный текст Яндекса (LyricFind; 404 = нет прав);
  //   2) /lyrics TEXT — простой текст того же эндпоинта;
  //   3) LRCLIB — синхронный по «исполнитель + название»;
  //   4) /supplement — plain-текст Яндекса без подписи (fullLyrics).
  // Каждый шаг — независимая лямбда с захватом по значению: самоссылающуюся
  // локальную std::function с захватом по ссылке использовать нельзя — колбэк
  // выполняется после выхода из функции, ссылка висит (крэш).
  // [diag] временно qWarning: LogManager сбрасывает warning на диск сразу,
  // а info буферизуется до закрытия приложения — диагностика не видна вживую.
  const auto emitDone = [this, hash, source](const QVariantList& lines, const QString& step) {
    const qlonglong t0 = lines.isEmpty() ? 0
        : lines.first().toMap().value(QStringLiteral("time")).toLongLong();
    const qlonglong t1 = lines.isEmpty() ? 0
        : lines.last().toMap().value(QStringLiteral("time")).toLongLong();
    qWarning() << "[yandex][diag] текст из" << step << ": строк =" << lines.size()
               << "time[0] =" << t0 << "time[last] =" << t1;
    emit resultReady(
        QStringLiteral("getLyricInfo"),
        QVariantMap{{QStringLiteral("hash"), hash},
                    {QStringLiteral("info"), lines},
                    {QStringLiteral("translate"), QVariantList()}},
        source);
  };
  const auto lyricsFailed = [this, hash, source]() {
    emit resultReady(QStringLiteral("getLyricInfo"),
                     QVariantMap{{QStringLiteral("hash"), hash},
                                 {QStringLiteral("error"), 1}},
                     source);
  };
  // Шаг 4: supplement (plain-текст без подписи) — последний рубеж.
  const auto trySupplement = [this, hash, emitDone, lyricsFailed]() {
    client_.GetTrackSupplement(
        parseTrackId(hash),
        [this, hash, emitDone, lyricsFailed](bool ok, const QJsonDocument& doc,
                                             const QString& err) {
          if (ok) {
            const QString raw =
                doc.object().value(QStringLiteral("text")).toString();
            QVariantList lines;
            parseLrc(raw, lines);
            if (!lines.isEmpty()) {
              emitDone(lines, QStringLiteral("supplement"));
              return;
            }
          } else {
            qWarning() << "[yandex] supplement не получен:" << err;
          }
          lyricsFailed();
        });
  };
  // Шаг 3: LRCLIB (только синхронный); исполнителя/название/длительность
  // берём из метаданных трека.
  const auto tryLrclib = [this, hash, duration, emitDone, trySupplement]() {
    fetchTrackInfo(
        parseTrackId(hash),
        [this, duration, emitDone, trySupplement](const QVariantMap& info) {
          const QString title = info.value(QStringLiteral("songName")).toString();
          const QString artist =
              info.value(QStringLiteral("author_name")).toString();
          if (title.isEmpty()) {
            qWarning() << "[yandex][diag] LRCLIB пропущен: нет названия трека";
            trySupplement();
            return;
          }
          int seconds = info.value(QStringLiteral("timeLength")).toInt();
          if (seconds <= 0)
            seconds = duration / 1000;  // хост передаёт длительность в мс
          qWarning() << "[yandex][diag] LRCLIB запрос:" << artist << "-" << title
                     << "длительность, с =" << seconds;
          LyricsFallback::fetch(m_nam, this, artist, title, seconds,
                                [emitDone, trySupplement](const QVariantList& lyrics) {
                                  qWarning() << "[yandex][diag] LRCLIB ответ: строк ="
                                             << lyrics.size();
                                  if (!lyrics.isEmpty())
                                    emitDone(lyrics, QStringLiteral("LRCLIB"));
                                  else
                                    trySupplement();
                                });
        });
  };
  // Шаг 2: TEXT того же /lyrics.
  const auto requestText = [this, hash, emitDone, tryLrclib]() {
    client_.GetTrackLyrics(
        parseTrackId(hash), false,
        [this, hash, emitDone, tryLrclib](bool ok, const QJsonDocument& doc,
                                          const QString& err) {
          if (ok) {
            const QString raw =
                doc.object().value(QStringLiteral("text")).toString();
            QVariantList lines;
            parseLrc(raw, lines);
            if (!lines.isEmpty()) {
              emitDone(lines, QStringLiteral("TEXT"));
              return;
            }
          } else {
            qWarning() << "[yandex] текст (TEXT) не получен:" << err;
          }
          tryLrclib();
        });
  };
  // Шаг 1: LRC (с таймингами).
  client_.GetTrackLyrics(
      trackId, true,
      [this, hash, emitDone, requestText](bool ok, const QJsonDocument& doc,
                                          const QString& err) {
        if (ok) {
          const QString raw =
              doc.object().value(QStringLiteral("text")).toString();
          QVariantList lines;
          parseLrc(raw, lines);
          if (!lines.isEmpty()) {
            emitDone(lines, QStringLiteral("LRC"));
            return;
          }
        } else {
          qWarning() << "[yandex] текст (LRC) не получен:" << err;
        }
        requestText();
      });
}

// Разбирает LRC-текст (строки "[mm:ss.xx]текст", несколько таймингов на строку
// и голые строки) в список {time:мс, text} для контракта getLyricInfo.
// Строки без таймкода получают time=-1 — хост показывает их без привязки.
void YandexMusicPlugin::parseLrc(const QString& raw, QVariantList& out) {
  const QStringList rawLines = raw.split(QLatin1Char('\n'));
  QRegularExpression tsRe(QStringLiteral(R"(\[(\d{1,2}):(\d{2})(?:[.:](\d{1,3}))?\])"));
  for (const QString& lineRaw : rawLines) {
    const QString line = lineRaw.trimmed();
    if (line.isEmpty())
      continue;
    // Метаданные LRC ([ti:…], [ar:…], [offset:…], [by:…]) — пропускаем.
    if (line.startsWith(QLatin1Char('[')) && !line.contains(tsRe)) {
      const QString tag = line.mid(1, line.indexOf(QLatin1Char(':')) - 1).toLower();
      if (tag == QLatin1String("ti") || tag == QLatin1String("ar") ||
          tag == QLatin1String("al") || tag == QLatin1String("by") ||
          tag == QLatin1String("offset") || tag == QLatin1String("re") ||
          tag == QLatin1String("ve") || tag == QLatin1String("length"))
        continue;
    }
    QList<qint64> times;
    QString rest = line;
    QRegularExpressionMatchIterator it = tsRe.globalMatch(line);
    while (it.hasNext()) {
      const QRegularExpressionMatch m = it.next();
      const int min = m.captured(1).toInt();
      const int sec = m.captured(2).toInt();
      const QString frac = m.captured(3);
      qint64 ms = (min * 60 + sec) * 1000LL;
      if (!frac.isEmpty()) {
        // доли секунды: 1-3 цифры (xx, xx.x, xx.xx, xx.xxx)
        ms += qint64(frac.leftJustified(3, QLatin1Char('0'), true).toInt());
      }
      times.append(ms);
    }
    if (times.isEmpty()) {
      // Голая строка/восстановление — показываем без таймкода.
      QVariantMap l;
      l.insert(QStringLiteral("time"), -1);
      l.insert(QStringLiteral("text"), line);
      out.append(l);
      continue;
    }
    Q_UNUSED(rest);
    // После последнего "]" — текст строки (для нескольких таймингов один и тот же).
    const int textStart = line.lastIndexOf(QLatin1Char(']')) + 1;
    const QString text = line.mid(textStart).trimmed();
    if (text.isEmpty())
      continue;
    for (qint64 t : times) {
      QVariantMap l;
      l.insert(QStringLiteral("time"), t);
      l.insert(QStringLiteral("text"), text);
      out.append(l);
    }
  }
}

// Плейлист Яндекса → унифицированная карточка плейлиста. hash = "uid:kind",
// чтобы по нему потом получить треки (getPlaylistSongs разбирает этот ref).
QVariantMap YandexMusicPlugin::playlistToJson(const YmPlaylist& p) {
  QVariantMap m;
  m.insert(QStringLiteral("title"), p.name);
  m.insert(QStringLiteral("cover"), p.cover_url);
  m.insert(QStringLiteral("hash"), QStringLiteral("%1:%2").arg(p.uid).arg(p.id));
  m.insert(QStringLiteral("album"), p.description);   // подзаголовок карточки
  m.insert(QStringLiteral("playcount"), p.likes_count);
  m.insert(QStringLiteral("duration"), p.track_count); // «число треков» в UI
  m.insert(QStringLiteral("paytype"), 0);
  return m;
}

// Жанр Яндекса (категория меню «Обзор плейлистов») → {title, tagid, cover}.
// Обложка берётся из словаря images (ключ-размер → URL), если есть.
QVariantMap YandexMusicPlugin::genreToJson(const QJsonObject& g) {
  QVariantMap m;
  m.insert(QStringLiteral("title"), g.value("title").toString());
  if (m.value(QStringLiteral("title")).toString().isEmpty())
    m.insert(QStringLiteral("title"), g.value("name").toString());
  const QString tagId = g.value("id").toString();
  m.insert(QStringLiteral("tagid"), tagId);
  // Картинки жанра: {"208x208": "<url>", ...} — берём любую доступную.
  const QJsonObject images = g.value("images").toObject();
  if (!images.isEmpty()) {
    const QJsonValue first = images.begin().value();
    m.insert(QStringLiteral("cover"), first.toString());
  }
  return m;
}

// "uid:kind" → uid/kind плейлиста.
bool YandexMusicPlugin::parsePlaylistRef(const QString& hash, long& uid,
                                         long& kind) {
  const int colon = hash.indexOf(QLatin1Char(':'));
  if (colon <= 0 || colon == hash.size() - 1)
    return false;
  bool uidOk = false, kindOk = false;
  uid = hash.left(colon).toLongLong(&uidOk);
  kind = hash.mid(colon + 1).toLongLong(&kindOk);
  return uidOk && kindOk && uid > 0 && kind > 0;
}
