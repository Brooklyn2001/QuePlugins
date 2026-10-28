/* This file is part of Clementine.
   Copyright 2025, Yandex Music integration.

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

#include "yandexmusicalbum.h"

namespace {

long JsonLong(const QJsonValue& v) {
  return v.toVariant().toLongLong();
}

QJsonObject JsonObj(const QJsonObject& o, const char* key) {
  return o.value(key).toObject();
}

QString JsonCoverUrl(const QJsonObject& o, const char* key) {
  // Официальный API: поле "coverUri" (типа "//avatars.yandex.net/..." или
  // "avatars.yandex.net/..." без схемы).
  QString uri = o.value(key).toString();
  if (uri.isEmpty()) {
    // Или объект "cover": {"uri": ...} / {"url": ...}
    const QJsonObject cover = JsonObj(o, key);
    uri = cover.value("uri").toString().isEmpty()
              ? cover.value("url").toString()
              : cover.value("uri").toString();
  }
  // Приводим к полному https-URL независимо от того, какой бессхемный
  // вариант вернул API.
  if (!uri.isEmpty() && !uri.startsWith("http://") &&
      !uri.startsWith("https://")) {
    if (uri.startsWith("//")) uri.remove(0, 2);
    uri = "https://" + uri;
  }
  // coverUri содержит плейсхолдер размера "%%": заменяем на конкретный
  // размер, иначе URL невалиден (404) и обложка не загрузится.
  if (uri.contains("%%")) uri.replace("%%", "400x400");
  return uri;
}

QString JsonTitle(const QJsonObject& o) {
  QString t = o.value("title").toString();
  if (!t.isEmpty()) return t;
  return o.value("name").toString();
}

QString FirstArtistName(const QJsonObject& o) {
  // Официально трек: "artists": [{...}] (массив). Упрощённо — первый.
  const QJsonArray artists = o.value("artists").toArray();
  if (!artists.isEmpty()) {
    return artists.first().toObject().value("name").toString();
  }
  return JsonObj(o, "artist").value("name").toString();
}

}  // namespace

YmTrack YmTrack::FromJson(const QJsonObject& o) {
  YmTrack t;
  t.id = JsonLong(o.value("id"));
  t.name = JsonTitle(o);
  t.artist = FirstArtistName(o);
  const QJsonArray albums = o.value("albums").toArray();
  QJsonObject first_album;
  if (!albums.isEmpty()) {
    first_album = albums.first().toObject();
    t.album = JsonTitle(first_album);
    t.year = first_album.value("year").toInt();
  } else {
    t.album = JsonTitle(JsonObj(o, "album"));
  }
  t.duration_ms = o.value("durationMs").toInt();
  t.genre_id = o.value("genreId").toInt();
  t.volume = o.value("volume").toInt();
  t.track = o.value("track").toInt();
  t.cover_url = JsonCoverUrl(o, "coverUri");
  if (t.cover_url.isEmpty()) t.cover_url = JsonCoverUrl(o, "cover");
  // В API Яндекс Музыки coverUri обычно лежит в albums[0], а не у самого
  // трека — подхватываем его как fallback, чтобы была обложка.
  if (t.cover_url.isEmpty() && !first_album.isEmpty()) {
    t.cover_url = JsonCoverUrl(first_album, "coverUri");
    if (t.cover_url.isEmpty()) t.cover_url = JsonCoverUrl(first_album, "cover");
  }
  t.quality_index = o.value("qualityIndex").toInt();
  t.is_favorite = o.value("isFavorite").toInt();
  t.available_to = o.value("availableTo").toString();
  t.is_playable = o.value("playable").toBool(true);
  t.available = o.value("available").toBool(true) &&
                o.value("availableForStreaming").toBool(true);
  return t;
}

QString YmTrack::Url() const {
  return QString("yandexmusic://track/%1").arg(id);
}

YmArtist YmArtist::FromJson(const QJsonObject& o) {
  YmArtist a;
  a.id = JsonLong(o.value("id"));
  a.name = o.value("name").toString();
  a.cover_url = JsonCoverUrl(o, "coverUri");
  if (a.cover_url.isEmpty()) a.cover_url = JsonCoverUrl(o, "cover");
  return a;
}

YmAlbum YmAlbum::FromJson(const QJsonObject& o) {
  YmAlbum a;
  a.id = JsonLong(o.value("id"));
  a.name = JsonTitle(o);
  a.type = o.value("type").toString();
  a.year = o.value("year").toInt();
  a.track_count = o.value("trackCount").toInt();
  if (a.track_count == 0) a.track_count = o.value("tracksCount").toInt();
  a.popularity = o.value("popularity").toInt();
  a.cover_url = JsonCoverUrl(o, "coverUri");
  if (a.cover_url.isEmpty()) a.cover_url = JsonCoverUrl(o, "cover");
  a.is_favorite = o.value("isFavorite").toInt();
  const QJsonArray artists = o.value("artists").toArray();
  if (!artists.isEmpty()) {
    a.artist = YmArtist::FromJson(artists.first().toObject());
  } else if (!JsonObj(o, "primaryArtist").isEmpty()) {
    a.artist = YmArtist::FromJson(JsonObj(o, "primaryArtist"));
  }
  return a;
}

YmPlaylist YmPlaylist::FromJson(const QJsonObject& o) {
  YmPlaylist p;
  // Плейлисты Яндекса идентифицируются полем "kind" (всегда число); "id"
  // тоже присутствует. Для запросов треков нужен именно kind.
  p.id = JsonLong(o.value("kind").isUndefined() ? o.value("id")
                                                : o.value("kind"));
  p.uid = JsonLong(o.value("uid"));
  p.name = o.value("title").toString();
  if (p.name.isEmpty()) p.name = o.value("name").toString();
  p.type = o.value("type").toString();
  p.description = o.value("description").toString();
  p.track_count = o.value("trackCount").toInt();
  if (p.track_count == 0) p.track_count = o.value("tracksCount").toInt();
  p.popularity = o.value("popularity").toInt();
  p.likes_count = o.value("likesCount").toInt();
  p.cover_url = JsonCoverUrl(o, "coverUri");
  if (p.cover_url.isEmpty()) p.cover_url = JsonCoverUrl(o, "cover");
  // Если обложки нет напрямую — берём из "owner.cover" или ogImage.
  if (p.cover_url.isEmpty()) p.cover_url = JsonCoverUrl(o, "ogImage");
  return p;
}

YmRadio YmRadio::FromJson(const QJsonObject& o) {
  YmRadio r;
  // id станции — объект {"type":"genre", "tag":"pop"}. Роторный API принимает
  // полный id в формате "<type>:<tag>" (например "genre:pop").
  const QJsonValue idVal = o.value("id");
  if (idVal.isObject()) {
    const QJsonObject idObj = idVal.toObject();
    const QString type = idObj.value("type").toString();
    const QString tag = idObj.value("tag").toString();
    r.id = type + ":" + tag;
  } else if (idVal.isString()) {
    r.id = idVal.toString();
  }
  r.name = o.value("name").toString();
  if (r.name.isEmpty()) r.name = o.value("title").toString();
  r.description = o.value("description").toString();
  r.cover_url = JsonCoverUrl(o, "coverUri");
  if (r.cover_url.isEmpty()) r.cover_url = JsonCoverUrl(o, "cover");
  r.is_active = o.value("active").toBool(false);
  return r;
}

namespace ym_json {

// Разбирает "items" обёртку v1 API: {"items": [...], "total": N}
// (или плоский массив, если обёртки нет).
template <typename T, typename FromJsonFn>
QList<T> ParseList(const QJsonValue& value, FromJsonFn fromJson) {
  QList<T> result;
  QJsonArray arr;
  if (value.isObject()) {
    const QJsonObject o = value.toObject();
    // API Яндекс Музыки для списков использует то "items", то "results"
    // (например, /search отдаёт треки в tracks.results). Читаем оба.
    arr = o.value("items").toArray();
    if (arr.isEmpty()) arr = o.value("results").toArray();
  } else if (value.isArray()) {
    arr = value.toArray();
  }
  for (const QJsonValue& item : arr) {
    if (item.isObject()) {
      result.append(fromJson(item.toObject()));
    }
  }
  return result;
}

QList<YmTrack> ParseTracks(const QJsonValue& value) {
  return ParseList<YmTrack>(value, &YmTrack::FromJson);
}

QList<YmAlbum> ParseAlbums(const QJsonValue& value) {
  return ParseList<YmAlbum>(value, &YmAlbum::FromJson);
}

QList<YmPlaylist> ParsePlaylists(const QJsonValue& value) {
  return ParseList<YmPlaylist>(value, &YmPlaylist::FromJson);
}

QList<YmArtist> ParseArtists(const QJsonValue& value) {
  return ParseList<YmArtist>(value, &YmArtist::FromJson);
}

QList<YmRadio> ParseRadios(const QJsonValue& value) {
  return ParseList<YmRadio>(value, &YmRadio::FromJson);
}

}  // namespace ym_json
