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

#ifndef YANDEXMUSICAPICLIENT_H_
#define YANDEXMUSICAPICLIENT_H_

#include <functional>

#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>

#include "yandexmusicalbum.h"

// Асинхронный HTTP-клиент неофициального OpenAPI Яндекс Музыки v1
// (https://api.music.yandex.ru). Все запросы выполняются через
// QNetworkAccessManager; результат передаётся в колбэк.
class YandexMusicApiClient : public QObject {
  Q_OBJECT

  public:
   using Callback = std::function<void(bool ok, const QJsonDocument& doc,
                                       const QString& error)>;

   explicit YandexMusicApiClient(QObject* parent = nullptr);

   void SetToken(const QString& token);
   bool HasToken() const { return !token_.isEmpty(); }
   QString token() const { return token_; }
   long uid() const { return uid_; }

   // --- Core API calls (async) ---

   void GetAlbums(int limit, int offset, Callback cb);
   void GetAlbumTracks(long albumId, int limit, int offset, Callback cb);
   void GetArtists(int limit, int offset, Callback cb);
   void GetPlaylists(int limit, int offset, Callback cb);
   void GetPlaylistTracks(long playlistId, int limit, int offset, Callback cb);
   void GetRadios(int limit, int offset, Callback cb);
   // Поиск. page/pageSize передаются в query API (page начиная с 0).
   void Search(const QString& query, int page, int pageSize, Callback cb);

   // Коллекция: все лайкнутые треки пользователя (только id/albumId).
   void GetLikedTracks(int limit, int offset, Callback cb);
   // Добавить трек в «Мне нравится»: POST /users/{uid}/likes/tracks/add.
   void AddLikedTrack(long trackId, Callback cb);
   // Убрать трек из «Мне нравится»: POST /users/{uid}/likes/tracks/remove.
   void RemoveLikedTrack(long trackId, Callback cb);
   // Полные данные треков по списку id (батчами, до ~100 за раз).
   void GetTracksByIds(const QList<long>& ids, Callback cb);
   // Категории жанров для меню «Обзор плейлистов»: GET /genres (без OAuth).
   // Снимает обёртку result → массив объектов Genre.
   void GetGenres(Callback cb);
   // Персональный фид/радар (ежедневные рекомендации): GET /feed (OAuth).
   // result → { generatedPlaylists: [...] }.
   void GetFeed(Callback cb);
   // Блоки landing (популярные плейлисты): GET /landing3?blocks=<names> (OAuth).
   // result → { blocks: [...] }.
   void GetLanding(const QString& blocks, Callback cb);
   // Плейлисты по тегу/жанру: GET /tags/{tagId}/playlist-ids (OAuth).
   // result → { ids: [{uid,kind}, ...] } — только идентификаторы.
   void GetTagPlaylistIds(const QString& tagId, Callback cb);
   // Треки плейлиста владельца <uid> с номером <kind>
   // (GET /users/{uid}/playlists/{kind}, OAuth). result → Playlist.
   void GetPlaylistSongs(long uid, long kind, Callback cb);
   // Плейлист целиком (для карточки/списка): GET /users/{uid}/playlists/{kind},
   // возвращает сам объект Playlist (result → object).
   void GetPlaylist(long uid, long kind, Callback cb);
   // «Моя волна»: текущий батч треков персонального радио.
   void GetMyWave(Callback cb);
   // Роторная станция: треки станции для проигрывания радио.
   // stationId в формате "<type>:<tag>" (например "genre:pop").
   void GetRotorTracks(const QString& stationId, Callback cb);

   // TracksApi.get: get a playable stream URL (mp3/m4a) for a track.
   // `max_bitrate_kbps` > 0 выбирает лучший mp3-вариант с битрейтом не выше
   // запрошенного (иначе ближайший); 0 = максимум (поведение по умолчанию).
   void GetStreamUrl(long trackId, const QString& format, int max_bitrate_kbps,
                     Callback cb);

   // Fetches the first bytes of an audio stream (Range: bytes=0-N) so callers
   // can parse format headers (e.g. the MPEG audio frame header) without
   // downloading the whole file. Returns up to `maxBytes` on success.
   using BytesCallback = std::function<void(bool ok, const QByteArray& bytes)>;
   void FetchStreamHeader(const QUrl& url, int maxBytes, BytesCallback cb);

   // UserApi.getUserInfo: validate the current token, returns the user.
   void GetUserInfo(Callback cb);

   // Лирика без подписи: GET /tracks/{id}/supplement → result.lyrics.fullLyrics
   // (plain-текст). Возвращает {"text": "<raw>"}; текста нет → ok с пустым text.
   void GetTrackSupplement(long trackId, Callback cb);

   // Тексты: GET /tracks/{id}/lyrics (современный эндпоинт, требует авторизацию
   // и HMAC-подпись). timed=true → format=LRC (с таймингами), false → TEXT.
   // Возвращает текст в doc={"text": "<raw>"}.
   void GetTrackLyrics(long trackId, bool timed, Callback cb);

   // --- OAuth token exchange (async, form-encoded POST) ---

   void ExchangeCodeForToken(const QString& clientId, const QString& code,
                             const QString& redirectUri, Callback cb);
   void RefreshToken(const QString& clientId, const QString& refreshToken,
                     Callback cb);

   // Статичные константы OAuth-клиента (client id, ссылка авторизации).
   static const char* kClientId;
   static const char* kRedirectUri;
   static const char* kAccountBase;

  private:
   void Request(const QUrl& url, const QByteArray* postBody, Callback cb);
   // Общий POST add/remove трека в «Мне нравится»; like=true → add.
   void SetLikedTrack(long trackId, bool like, Callback cb);

   QNetworkAccessManager* network_ = nullptr;
   QString token_;
   long uid_ = 0;

   static const char* kApiBase;      // "https://api.music.yandex.ru"
   static const char* kApiV1;        // "" (путь без префикса версии)
   static const char* kOAuthUrl;     // "https://oauth.yandex.ru/token"
};

#endif  // YANDEXMUSICAPICLIENT_H_
