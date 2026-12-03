// SPDX-License-Identifier: Apache-2.0
// Yandex Music plugin for QueMusic — нативный источник музыки (sourceIndex 3).
#pragma once

#include <QNetworkAccessManager>
#include <QObject>
#include <QString>

#include "yandexmusicapiclient.h"
#include "plugins/musicsource/IMusicSourcePlugin.h"

// Реализация IMusicSourcePlugin для Яндекс Музыки.
// Поток: searchSongs -> getMusicInfo(hash=trackId) -> getLyricInfo(hash).
// Авторизация: getOAuthUrl() открывает страницу с токеном (response_type=token),
// setToken() сохраняет его; hasAuth()/authState() валидируются через /account/status.
class YandexMusicPlugin : public IMusicSourcePlugin {
  Q_OBJECT
  Q_PLUGIN_METADATA(IID QueMusicMusicSourcePlugin_iid)
  Q_INTERFACES(IMusicSourcePlugin)

 public:
  explicit YandexMusicPlugin(QObject* parent = nullptr);

  // IMusicSourcePlugin: метаданные
  QString id() const override { return QStringLiteral("yandex-music"); }
  QString displayName() const override { return QStringLiteral("Яндекс Музыка"); }
  QString version() const override { return QStringLiteral("1.0.0"); }
  int sourceIndex() const override { return 3; }
  QString sourceColor() const override { return QStringLiteral("#FFDB04"); }
  QString authState() const override;
  bool hasAuth() const override;

  // IMusicSourcePlugin: конфиг/авторизация
  void loadSettings() override;
  QString getOAuthUrl() const override;
  void setToken(const QString& token) override;
  void logout() override;

  // IMusicSourcePlugin: API источника
  void searchSongs(const QString& keyword, int type, int page, int pageSize) override;
  void getMusicInfo(const QString& hash, int type) override;
  void getLyricInfo(const QString& hash, int duration) override;

  // IMusicSourcePlugin: рекомендации и плейлисты (HomePage)
  void getPlaylistMenu(int type) override;                  // категории жанров (не используется)
  void getHotPlaylistMenu(int type) override;               // категории жанров → /genres
  void getHotPlaylists(int page, int pageSize) override;    // популярные плейлисты → /landing3
  void getMusicPlaylists(const QString& tagid, int page, int pageSize) override; // плейлисты тега
  void getPlaylistSongs(const QString& listid, int page, int pageSize) override; // треки плейлиста
  void getPersonalRadar(int page, int pageSize) override;   // ежедневные рекомендации → /feed
  void getMyWave(int page, int pageSize) override;          // «Моя волна» → /rotor/station/user:onyourwave
  void getUserPlaylists(int page, int pageSize) override;   // «Коллекция» → /users/{uid}/playlists/list
  void getLikedSongs(int page, int pageSize) override;
  void setLike(const QString& hash, bool like) override;      // «Мне нравится» → /users/{uid}/likes/tracks

 private:
  long parseTrackId(const QString& hash) const;
  // Возвращает songName/author_name/album_img/timeLength по ID трека.
  void fetchTrackInfo(long trackId, const std::function<void(const QVariantMap&)>& cb);
  // Начинает асинхронную валидацию токена через /account/status.
  void validateToken();
  // Разбирает LRC-текст в список {time:мс, text} для контракта getLyricInfo.
  static void parseLrc(const QString& raw, QVariantList& out);
  // Плейлист Яндекса → унифицированная карточка плейлиста (hash = "uid:kind").
  static QVariantMap playlistToJson(const YmPlaylist& p);
  // Жанр (категория) → унифицированная карточка категории {title, tagid, cover}.
  static QVariantMap genreToJson(const QJsonObject& g);
  // "uid:kind" плейлиста → uid/kind (для getPlaylistSongs). true если разобрано.
  static bool parsePlaylistRef(const QString& hash, long& uid, long& kind);

  YandexMusicApiClient client_;
  // Отдельный NAM для LRCLIB-фолбэка текстов (клиент Яндекса не отдаёт свой).
  QNetworkAccessManager* m_nam = nullptr;
  QString m_token;
  long m_uid = 0;
  bool m_validating = false;
};
