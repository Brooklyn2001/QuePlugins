// SPDX-License-Identifier: Apache-2.0
// Apple Music plugin for QueMusic — нативный источник музыки (sourceIndex 5).
// Порт api/platform/AppleMusicApi из оригинального QueMusic (BroNekoX/QueMusic)
// на контракт IMusicSourcePlugin.
#pragma once

#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QUrlQuery>

#include <functional>

#include "plugins/musicsource/IMusicSourcePlugin.h"

// Каталог Apple Music доступен анонимно через публичный iTunes Search/Lookup
// API и RSS чарты Apple. Воспроизведение — только превью (previewUrl, ~30–90 с);
// полные треки защищены DRM. Личная медиатека (плейлисты) требует двух токенов
// с music.apple.com: developerToken (JWT из запросов amp-api) и Media-User-Token
// (cookie). Вставляются одной строкой через «|».
class AppleMusicPlugin : public IMusicSourcePlugin {
  Q_OBJECT
  Q_PLUGIN_METADATA(IID QueMusicMusicSourcePlugin_iid)
  Q_INTERFACES(IMusicSourcePlugin)

 public:
  explicit AppleMusicPlugin(QObject* parent = nullptr);

  // IMusicSourcePlugin: метаданные
  QString id() const override { return QStringLiteral("apple-music"); }
  QString displayName() const override { return QStringLiteral("Apple Music"); }
  QString version() const override { return QStringLiteral("1.0.0"); }
  int sourceIndex() const override { return 5; }
  QString sourceColor() const override { return QStringLiteral("#FA243C"); }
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

  void get(const QUrl& url, const JsonCallback& done);
  // Запрос к личной медиатеке (amp-api): нужны оба токена.
  void getUser(const QString& path, const QUrlQuery& query, const JsonCallback& done);
  void search(const QString& term, const QString& entity, int page, int pageSize,
              const QString& action);
  void lookupTracks(const QString& id, int page, int pageSize, const QString& action);
  void rss(const QString& action, bool albums, int page, int pageSize);

  static QVariantMap track(const QJsonObject& object);
  static QVariantMap album(const QJsonObject& object);
  static QVariantMap rssItem(const QJsonObject& object, bool asAlbum);
  static QString artwork(QString url);
  static QString idOf(const QJsonObject& object, const char* key);

  QNetworkAccessManager* m_nam = nullptr;
  QString m_userToken;       // Media-User-Token (cookie music.apple.com)
  QString m_developerToken;  // JWT из запросов веб-плеера к amp-api
};
