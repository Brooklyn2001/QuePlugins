// SPDX-License-Identifier: Apache-2.0
// Spotify plugin for QueMusic — нативный источник музыки (sourceIndex 4).
// Порт api/platform/SpotifyApi из оригинального QueMusic (BroNekoX/QueMusic)
// на контракт IMusicSourcePlugin.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QTcpServer>
#include <QUrlQuery>

#include <functional>

#include "plugins/musicsource/IMusicSourcePlugin.h"

// Spotify Web API (api.spotify.com/v1). Авторизация — OAuth PKCE через
// accounts.spotify.com (доступен даже когда open.spotify.com блокируется):
// пользователь создаёт приложение на developer.spotify.com, вставляет Client ID,
// входит в браузере; плагин ловит redirect на 127.0.0.1:43821 и хранит
// refresh-token (автообновление без VPN). Запасные пути: прямой access-token
// и legacy-обмен cookie sp_dc. ВАЖНО: воспроизведение — только 30-секундные
// превью (preview_url); полные треки Spotify не отдаёт.
class SpotifyPlugin : public IMusicSourcePlugin {
  Q_OBJECT
  Q_PLUGIN_METADATA(IID QueMusicMusicSourcePlugin_iid)
  Q_INTERFACES(IMusicSourcePlugin)

 public:
  explicit SpotifyPlugin(QObject* parent = nullptr);

  // IMusicSourcePlugin: метаданные
  QString id() const override { return QStringLiteral("spotify"); }
  QString displayName() const override { return QStringLiteral("Spotify"); }
  QString version() const override { return QStringLiteral("1.0.0"); }
  int sourceIndex() const override { return 4; }
  QString sourceColor() const override { return QStringLiteral("#1DB954"); }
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
  void getPlaylistMenu(int type) override;
  void getMusicPlaylists(const QString& tagid, int page, int pageSize) override;
  void getPlaylistSongs(const QString& listid, int page, int pageSize) override;
  void getRecommendSongs(int page, int pageSize) override;
  void getHotPlaylistMenu(int type) override;
  void getHotPlaylists(int page, int pageSize) override;
  void getNewSongs(int type, int page, int pageSize) override;
  void getAllToplist() override;
  void getMusicToplist(int page, int pageSize, int rankid) override;
  void getHotSingers(int page, int pageSize) override;
  void getSingerCategory(int area, int page, int pageSize) override;
  void getSingerSongs(const QString& singerid, int page, int pageSize) override;
  void getComments(const QString& hash, int page, int pageSize) override;
  void getPersonalFm(int page, int pageSize) override;
  void getPersonalRadar(int page, int pageSize) override;
  void getMyWave(int page, int pageSize) override;
  void getUserPlaylists(int page, int pageSize) override;
  void getLikedSongs(int page, int pageSize) override;
  void setLike(const QString& hash, bool like) override;

 private:
  using JsonCallback = std::function<void(const QJsonObject&)>;
  using TokenCallback = std::function<void(bool)>;

  // Кэширует access-token до истечения; обновляет через refresh-token,
  // при его отсутствии — legacy-обменом cookie sp_dc.
  void ensureToken(const TokenCallback& done);
  void get(const QString& path, const QUrlQuery& query, const JsonCallback& done);
  // Валидация входа: GET /v1/me → m_userId (для authState "ready:<id>").
  void validateToken();
  void playlistTracks(const QString& id, int page, int pageSize, const QString& action);
  void recommendations(int page, int pageSize, const QString& action);
  void search(const QString& keyword, int type, int page, int pageSize, const QString& action);

  // OAuth PKCE: локальный callback-сервер, обмен code, обновление токена.
  // const — потому что вызывается из getOAuthUrl() const; состояние mutable.
  void startOAuthServer() const;
  QString buildAuthorizeUrl() const;
  void exchangeCode(const QString& code);
  void refreshAccessToken(const TokenCallback& done);
  void applyTokenResponse(const QJsonObject& json);
  void postForm(const QUrl& url, const QUrlQuery& form, const JsonCallback& done);

  static QVariantMap track(const QJsonObject& object);
  static QVariantMap playlist(const QJsonObject& object);
  static QVariantMap album(const QJsonObject& object);
  static QVariantMap artist(const QJsonObject& object);
  static QString imageOf(const QJsonObject& object);

  QNetworkAccessManager* m_nam = nullptr;
  QString m_clientId;      // Client ID приложения пользователя (developer.spotify.com)
  QString m_refreshToken;  // долгоживущий refresh-token OAuth
  QString m_directToken;   // прямой access-token веб-плеера (путь без Premium)
  QString m_cookie;        // legacy: значение sp_dc
  QString m_token;         // короткоживущий access-token
  QString m_userId;        // id пользователя из /v1/me (признак валидного входа)
  qint64 m_expiry = 0;
  bool m_tokenPending = false;
  bool m_validating = false;
  QList<TokenCallback> m_waiters;

  mutable QString m_pkceVerifier;
  mutable QTcpServer* m_oauthServer = nullptr;
};
