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

#ifndef YANDEXMUSICALBUM_H_
#define YANDEXMUSICALBUM_H_

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QString>

// Данные-модели для неофициального OpenAPI Яндекс Музыки
// (https://api.music.yandex.net). Структуры соответствуют JSON-ответам.

struct YmTrack {
  long id = 0;
  QString name;
  QString artist;
  QString album;
  int duration_ms = 0;
  int genre_id = 0;
  int year = 0;
  int volume = 0;
  int track = 0;
  QString cover_url;
  int quality_index = 0;
  int is_favorite = 0;
  QString available_to;
  bool is_playable = true;
  bool available = false;

  static YmTrack FromJson(const QJsonObject& o);

  // Прямой URL для URL-хендлера: yandexmusic://track/<id>
  QString Url() const;
};

struct YmArtist {
  long id = 0;
  QString name;
  QString cover_url;

  static YmArtist FromJson(const QJsonObject& o);
};

struct YmAlbum {
  long id = 0;
  QString name;
  QString type;
  int year = 0;
  int track_count = 0;
  int popularity = 0;
  QString cover_url;
  int is_favorite = 0;
  YmArtist artist;

  static YmAlbum FromJson(const QJsonObject& o);
};

struct YmPlaylist {
  long id = 0;        // идентификатор плейлиста (поле kind)
  long uid = 0;       // id владельца плейлиста (для запроса его треков)
  QString name;
  QString type;
  QString description;
  int track_count = 0;
  int popularity = 0;
  int likes_count = 0;
  QString cover_url;

  static YmPlaylist FromJson(const QJsonObject& o);
};

struct YmRadio {
  // Идентификатор станции в ротор-формате "<type>:<tag>", например
  // "genre:pop" или "personal:hits". Используется в /rotor/station/<id>/...
  QString id;
  QString name;
  QString description;
  QString cover_url;
  bool is_active = false;

  static YmRadio FromJson(const QJsonObject& o);
};

// Контейнеры для списочных результатов API (v1: {"items": [...], "total": N})
struct YmTrackList {
  QList<YmTrack> tracks;
  int total = 0;
};
struct YmAlbumList {
  QList<YmAlbum> albums;
  int total = 0;
};
struct YmPlaylistList {
  QList<YmPlaylist> playlists;
  int total = 0;
};
struct YmArtistList {
  QList<YmArtist> artists;
  int total = 0;
};
struct YmRadioList {
  QList<YmRadio> radios;
  int total = 0;
};
struct YmSearchResults {
  QList<YmTrack> tracks;
  QList<YmAlbum> albums;
  QList<YmArtist> artists;
};
struct YmStreamInfo {
  bool available = false;
  QString audio;
  int bitrate = 0;
  QString album;
  QString artist;
  QString track;
  int duration_ms = 0;
};

// Хелпер-функции для разборки типичных JSON-структур API
namespace ym_json {

// Разбирает массив объектов "tracks" (или произвольный QJsonArray) в список треков.
// Поддерживает как плоский массив, так и обёртку {"items": [...]}
QList<YmTrack> ParseTracks(const QJsonValue& value);
QList<YmAlbum> ParseAlbums(const QJsonValue& value);
QList<YmPlaylist> ParsePlaylists(const QJsonValue& value);
QList<YmArtist> ParseArtists(const QJsonValue& value);
QList<YmRadio> ParseRadios(const QJsonValue& value);

}  // namespace ym_json

#endif  // YANDEXMUSICALBUM_H_
