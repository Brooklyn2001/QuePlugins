// SPDX-License-Identifier: Apache-2.0
// Apple Music plugin for QueMusic — нативный источник музыки (sourceIndex 5).
#include "applemusicplugin.h"

#include "ApiCommon.h"
#include "ApiHttp.h"
#include "LyricsFallback.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QSet>
#include <QSettings>
#include <QUrlQuery>

namespace {

const QByteArray kUa = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                       "(KHTML, like Gecko) Chrome/124.0 Safari/537.36";
const QByteArray kReferer = "https://music.apple.com/";
const QString kCountry = QStringLiteral("us");
const QString kRss =
    QStringLiteral("https://rss.marketingtools.apple.com/api/v2/us/music/most-played/25/");
// «Плейлисты» iTunes API не отдаёт — категории ищем как альбомы по seed-запросам.
const QStringList kMenuTitles{QStringLiteral("Поп"), QStringLiteral("Рок"),
                              QStringLiteral("Электроника"), QStringLiteral("Джаз"),
                              QStringLiteral("Классика"), QStringLiteral("Хип-хоп")};
const QStringList kMenuIds{QStringLiteral("pop"), QStringLiteral("rock"),
                           QStringLiteral("electronic"), QStringLiteral("jazz"),
                           QStringLiteral("classical"), QStringLiteral("hip hop")};

QUrlQuery pageQuery(int page, int pageSize)
{
    QUrlQuery query;
    const int size = qBound(1, pageSize, 200);
    query.addQueryItem(QStringLiteral("limit"), QString::number(size));
    query.addQueryItem(QStringLiteral("offset"),
                       QString::number((qMax(1, page) - 1) * size));
    query.addQueryItem(QStringLiteral("country"), kCountry);
    return query;
}

QString extOf(const QUrl &url, const QString &fallback)
{
    const QString suffix = QFileInfo(url.path()).suffix();
    return suffix.isEmpty() ? fallback : suffix;
}

} // namespace

AppleMusicPlugin::AppleMusicPlugin(QObject *parent)
    : IMusicSourcePlugin(parent), m_nam(new QNetworkAccessManager(this))
{
}

QString AppleMusicPlugin::authState() const
{
    // uid веб-плеер не отдаёт дешёвым запросом — признаком входа считаем
    // наличие обоих токенов (валидность проверяется запросом медиатеки).
    if (hasAuth())
        return QStringLiteral("ready:apple");
    return QStringLiteral("none");
}

bool AppleMusicPlugin::hasAuth() const
{
    return !m_userToken.isEmpty() && !m_developerToken.isEmpty();
}

// Вызывается хостом перед каждым запросом — только дешёвое чтение QSettings.
void AppleMusicPlugin::loadSettings()
{
    QSettings settings;
    const QString dev =
        settings.value(QStringLiteral("Plugins/apple-music/developerToken")).toString();
    const QString user =
        settings.value(QStringLiteral("Plugins/apple-music/userToken")).toString();
    if (dev == m_developerToken && user == m_userToken)
        return;
    m_developerToken = dev;
    m_userToken = user;
    emit authStateChanged();
}

QString AppleMusicPlugin::getOAuthUrl() const
{
    // OAuth нет: токены копируются из DevTools веб-плеера music.apple.com.
    return QStringLiteral("https://music.apple.com");
}

void AppleMusicPlugin::setToken(const QString &token)
{
    // Формат: "developerToken|Media-User-Token" (разделитель также допускает перевод строки).
    QString input = token.trimmed();
    input.replace(QLatin1Char('\n'), QLatin1Char('|'));
    const int sep = input.indexOf(QLatin1Char('|'));
    QString dev, user;
    if (sep >= 0) {
        dev = input.left(sep).trimmed();
        user = input.mid(sep + 1).trimmed();
    } else {
        // Одна часть: JWT похож на developerToken (три сегмента через точку),
        // остальное считаем Media-User-Token.
        if (input.count(QLatin1Char('.')) == 2 && input.startsWith(QStringLiteral("eyJ")))
            dev = input;
        else
            user = input;
    }
    m_developerToken = dev;
    m_userToken = user;
    QSettings settings;
    if (dev.isEmpty() && user.isEmpty()) {
        settings.remove(QStringLiteral("Plugins/apple-music/developerToken"));
        settings.remove(QStringLiteral("Plugins/apple-music/userToken"));
        emit authStateChanged();
        return;
    }
    settings.setValue(QStringLiteral("Plugins/apple-music/developerToken"), dev);
    settings.setValue(QStringLiteral("Plugins/apple-music/userToken"), user);
    emit authStateChanged();
}

void AppleMusicPlugin::logout()
{
    m_developerToken.clear();
    m_userToken.clear();
    QSettings settings;
    settings.remove(QStringLiteral("Plugins/apple-music/developerToken"));
    settings.remove(QStringLiteral("Plugins/apple-music/userToken"));
    emit authStateChanged();
}

void AppleMusicPlugin::get(const QUrl &url, const JsonCallback &done)
{
    ApiHttp::getJson(m_nam, this, url, kUa, kReferer, {}, done);
}

void AppleMusicPlugin::getUser(const QString &path, const QUrlQuery &query,
                               const JsonCallback &done)
{
    if (!hasAuth()) {
        done(QJsonObject{{QStringLiteral("error"), -1},
                         {QStringLiteral("message"),
                          QStringLiteral("Apple Music: вставьте developerToken и Media-User-Token в настройках")}});
        return;
    }
    QUrl url(QStringLiteral("https://amp-api.music.apple.com") + path);
    if (!query.isEmpty())
        url.setQuery(query);
    ApiHttp::getJson(m_nam, this, url, kUa, kReferer, {}, done,
                     {{"Authorization", "Bearer " + m_developerToken.toUtf8()},
                      {"Media-User-Token", m_userToken.toUtf8()},
                      {"Origin", "https://music.apple.com"}});
}

QString AppleMusicPlugin::idOf(const QJsonObject &object, const char *key)
{
    const QJsonValue value = object.value(QLatin1String(key));
    return value.isString() ? value.toString()
                            : QString::number(value.toVariant().toLongLong());
}

QString AppleMusicPlugin::artwork(QString url)
{
    url.replace(QStringLiteral("100x100bb"), QStringLiteral("600x600bb"));
    return url;
}

QVariantMap AppleMusicPlugin::track(const QJsonObject &object)
{
    const QString id = idOf(object, "trackId");
    const QString title = object.value(QStringLiteral("trackName")).toString();
    if (id.isEmpty() || title.isEmpty())
        return {};

    // Играбельно только превью: нет previewUrl → платный бейдж.
    const bool preview = !object.value(QStringLiteral("previewUrl")).toString().isEmpty();
    QVariantMap item = ApiCommon::song(
        title, object.value(QStringLiteral("artistName")).toString(),
        artwork(object.value(QStringLiteral("artworkUrl100")).toString()), id,
        object.value(QStringLiteral("trackTimeMillis")).toInt() / 1000,
        object.value(QStringLiteral("collectionName")).toString(),
        id, id, preview ? ApiCommon::kPaytypeFree : ApiCommon::kPaytypePaid);
    item.insert(QStringLiteral("id"), id);
    return item;
}

QVariantMap AppleMusicPlugin::album(const QJsonObject &object)
{
    const QString id = idOf(object, "collectionId");
    const QString title = object.value(QStringLiteral("collectionName")).toString();
    if (id.isEmpty() || title.isEmpty())
        return {};

    QVariantMap item = ApiCommon::song(
        title, object.value(QStringLiteral("artistName")).toString(),
        artwork(object.value(QStringLiteral("artworkUrl100")).toString()), id,
        object.value(QStringLiteral("trackCount")).toInt(), title, id, id);
    item.insert(QStringLiteral("id"), id);
    item.insert(QStringLiteral("tagid"), id);
    return item;
}

QVariantMap AppleMusicPlugin::rssItem(const QJsonObject &object, bool asAlbum)
{
    const QString id = idOf(object, "id");
    const QString title = object.value(QStringLiteral("name")).toString();
    if (id.isEmpty() || title.isEmpty())
        return {};

    const QString artist = object.value(QStringLiteral("artistName")).toString();
    const QString cover = artwork(object.value(QStringLiteral("artworkUrl100")).toString());
    QVariantMap item = asAlbum
        ? ApiCommon::song(title, artist, cover, id, 0, title, id, id)
        : ApiCommon::song(title, artist, cover, id);
    item.insert(QStringLiteral("id"), id);
    if (asAlbum)
        item.insert(QStringLiteral("tagid"), id);
    return item;
}

void AppleMusicPlugin::search(const QString &term, const QString &entity, int page,
                              int pageSize, const QString &action)
{
    const int source = sourceIndex();
    if (term.trimmed().isEmpty()) {
        emit resultReady(action, ApiCommon::listResult({}), source);
        return;
    }
    QUrl url(QStringLiteral("https://itunes.apple.com/search"));
    QUrlQuery query = pageQuery(page, pageSize);
    query.addQueryItem(QStringLiteral("term"), term);
    query.addQueryItem(QStringLiteral("media"), QStringLiteral("music"));
    query.addQueryItem(QStringLiteral("entity"), entity);
    url.setQuery(query);
    const bool albums = entity == QLatin1String("album");
    get(url, [this, action, albums, source](const QJsonObject &json) {
        const QJsonArray results = json.value(QStringLiteral("results")).toArray();
        QVariantList info;
        info.reserve(results.size());
        for (const QJsonValue &value : results) {
            const QVariantMap item = albums ? album(value.toObject()) : track(value.toObject());
            if (!item.isEmpty())
                info << item;
        }
        emit resultReady(action, ApiCommon::listResult(info, json), source);
    });
}

void AppleMusicPlugin::searchSongs(const QString &keyword, int type, int page, int pageSize)
{
    // type 3 = поиск текстов — собственного API нет, отдаём пустой список.
    if (type == 3) {
        emit resultReady(QStringLiteral("searchSongs"), ApiCommon::listResult({}), sourceIndex());
        return;
    }
    search(keyword, type == 0 ? QStringLiteral("song") : QStringLiteral("album"),
           page, pageSize, QStringLiteral("searchSongs"));
}

void AppleMusicPlugin::getPlaylistMenu(int type)
{
    Q_UNUSED(type);
    QVariantList info;
    info.reserve(kMenuTitles.size());
    for (int i = 0; i < kMenuTitles.size(); ++i)
        info << QVariantMap{{QStringLiteral("title"), kMenuTitles.at(i)},
                            {QStringLiteral("id"), kMenuIds.at(i)},
                            {QStringLiteral("category"), QStringLiteral("Жанры")}};
    emit resultReady(QStringLiteral("getPlaylistMenu"), ApiCommon::listResult(info), sourceIndex());
}

void AppleMusicPlugin::getMusicPlaylists(const QString &tagid, int page, int pageSize)
{
    search(tagid.isEmpty() ? QStringLiteral("pop") : tagid, QStringLiteral("album"),
           page, pageSize, QStringLiteral("getMusicPlaylists"));
}

void AppleMusicPlugin::lookupTracks(const QString &id, int page, int pageSize,
                                    const QString &action)
{
    const int source = sourceIndex();
    if (id.isEmpty()) {
        emit resultReady(action, ApiCommon::listResult({}), source);
        return;
    }
    QUrl url(QStringLiteral("https://itunes.apple.com/lookup"));
    QUrlQuery query = pageQuery(1, 200);
    query.addQueryItem(QStringLiteral("id"), id);
    query.addQueryItem(QStringLiteral("entity"), QStringLiteral("song"));
    url.setQuery(query);
    get(url, [this, action, page, pageSize, source](const QJsonObject &json) {
        // lookup отдаёт все треки разом (первым элементом — сам альбом/исполнитель);
        // страницы нарезаем здесь.
        const int size = qBound(1, pageSize, 50);
        const int start = (qMax(1, page) - 1) * size;
        QVariantList info;
        info.reserve(size);
        int valid = 0;
        for (const QJsonValue &value : json.value(QStringLiteral("results")).toArray()) {
            const QVariantMap item = track(value.toObject());
            if (item.isEmpty() || valid++ < start)
                continue;
            if (info.size() >= size)
                break;
            info << item;
        }
        emit resultReady(action, ApiCommon::listResult(info, json), source);
    });
}

void AppleMusicPlugin::getPlaylistSongs(const QString &listid, int page, int pageSize)
{
    lookupTracks(listid, page, pageSize, QStringLiteral("getPlaylistSongs"));
}

void AppleMusicPlugin::rss(const QString &action, bool albums, int page, int pageSize)
{
    const int source = sourceIndex();
    // RSS — фиксированный список из 25 позиций, второй страницы нет.
    if (page > 1) {
        emit resultReady(action, ApiCommon::listResult({}), source);
        return;
    }
    const int size = qBound(1, pageSize, 50);
    get(QUrl(kRss + (albums ? QStringLiteral("albums") : QStringLiteral("songs"))
             + QStringLiteral(".json")),
        [this, action, albums, size, source](const QJsonObject &json) {
            const QJsonArray results =
                json.value(QStringLiteral("feed")).toObject()
                    .value(QStringLiteral("results")).toArray();
            QVariantList info;
            info.reserve(qMin(size, int(results.size())));
            for (const QJsonValue &value : results) {
                const QVariantMap item = rssItem(value.toObject(), albums);
                if (!item.isEmpty())
                    info << item;
                if (info.size() >= size)
                    break;
            }
            emit resultReady(action, ApiCommon::listResult(info, json), source);
        });
}

void AppleMusicPlugin::getRecommendSongs(int page, int pageSize)
{
    rss(QStringLiteral("getRecommendSongs"), false, page, pageSize);
}

void AppleMusicPlugin::getHotPlaylistMenu(int type)
{
    Q_UNUSED(type);
    // HomePage читает у категорий поле tagid (конвенция Яндекс-плагина).
    emit resultReady(QStringLiteral("getHotPlaylistMenu"),
                     ApiCommon::listResult({QVariantMap{
                         {QStringLiteral("title"), QStringLiteral("Популярные альбомы")},
                         {QStringLiteral("tagid"), QStringLiteral("hot")},
                         {QStringLiteral("cover"), QString()}}}),
                     sourceIndex());
}

void AppleMusicPlugin::getHotPlaylists(int page, int pageSize)
{
    rss(QStringLiteral("getHotPlaylists"), true, page, pageSize);
}

void AppleMusicPlugin::getNewSongs(int type, int page, int pageSize)
{
    Q_UNUSED(type);
    rss(QStringLiteral("getNewSongs"), false, page, pageSize);
}

void AppleMusicPlugin::getAllToplist()
{
    emit resultReady(QStringLiteral("getAllToplist"),
                     ApiCommon::listResult({ApiCommon::song(
                         QStringLiteral("Apple Music: самые популярные треки"),
                         QStringLiteral("Apple Music"), QString(), QStringLiteral("0"))}),
                     sourceIndex());
}

void AppleMusicPlugin::getMusicToplist(int page, int pageSize, int rankid)
{
    Q_UNUSED(rankid);
    rss(QStringLiteral("getMusicToplist"), false, page, pageSize);
}

void AppleMusicPlugin::getHotSingers(int page, int pageSize)
{
    const int source = sourceIndex();
    if (page > 1) {
        emit resultReady(QStringLiteral("getHotSingers"), ApiCommon::listResult({}), source);
        return;
    }
    const int size = qBound(1, pageSize, 50);
    get(QUrl(kRss + QStringLiteral("songs.json")),
        [this, size, source](const QJsonObject &json) {
            const QJsonArray results =
                json.value(QStringLiteral("feed")).toObject()
                    .value(QStringLiteral("results")).toArray();
            QVariantList info;
            info.reserve(size);
            QSet<QString> seen;
            for (const QJsonValue &value : results) {
                const QJsonObject object = value.toObject();
                const QString id = idOf(object, "artistId");
                const QString name = object.value(QStringLiteral("artistName")).toString();
                if (id.isEmpty() || name.isEmpty() || seen.contains(id))
                    continue;
                seen.insert(id);
                QVariantMap item = ApiCommon::song(
                    name, QString(),
                    artwork(object.value(QStringLiteral("artworkUrl100")).toString()), id);
                item.insert(QStringLiteral("id"), id);
                info << item;
                if (info.size() >= size)
                    break;
            }
            emit resultReady(QStringLiteral("getHotSingers"), ApiCommon::listResult(info, json),
                             source);
        });
}

void AppleMusicPlugin::getSingerCategory(int area, int page, int pageSize)
{
    Q_UNUSED(area);
    getHotSingers(page, pageSize);
}

void AppleMusicPlugin::getSingerSongs(const QString &singerid, int page, int pageSize)
{
    lookupTracks(singerid, page, pageSize, QStringLiteral("getSingerSongs"));
}

void AppleMusicPlugin::getMusicInfo(const QString &hash, int type)
{
    const int source = sourceIndex();
    const QString id = hash.trimmed();
    if (id.isEmpty()) {
        emit resultReady(QStringLiteral("getMusicInfo"),
                         QVariantMap{{QStringLiteral("error"), -1},
                                     {QStringLiteral("hash"), id},
                                     {QStringLiteral("type"), type}},
                         source);
        return;
    }
    QUrl url(QStringLiteral("https://itunes.apple.com/lookup"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("id"), id);
    query.addQueryItem(QStringLiteral("entity"), QStringLiteral("song"));
    query.addQueryItem(QStringLiteral("country"), kCountry);
    url.setQuery(query);
    get(url, [this, id, type, source](const QJsonObject &json) {
        QJsonObject object;
        for (const QJsonValue &value : json.value(QStringLiteral("results")).toArray()) {
            if (value.toObject().value(QStringLiteral("wrapperType")).toString()
                    == QLatin1String("track")) {
                object = value.toObject();
                break;
            }
        }
        const QString preview = object.value(QStringLiteral("previewUrl")).toString();
        const QString title = object.value(QStringLiteral("trackName")).toString();
        if (preview.isEmpty() || title.isEmpty()) {
            // Полные треки Apple Music защищены DRM — без превью играть нечего.
            emit resultReady(QStringLiteral("getMusicInfo"),
                             QVariantMap{{QStringLiteral("error"), -1},
                                         {QStringLiteral("message"),
                                          QStringLiteral("Apple Music: для трека нет превью-адреса")},
                                         {QStringLiteral("hash"), id},
                                         {QStringLiteral("type"), type}},
                             source);
            return;
        }
        const QString cover = artwork(object.value(QStringLiteral("artworkUrl100")).toString());
        QVariantMap data{
            {QStringLiteral("url"), preview},
            {QStringLiteral("backup_url"), preview},
            {QStringLiteral("songName"), title},
            {QStringLiteral("author_name"), object.value(QStringLiteral("artistName")).toString()},
            {QStringLiteral("singer_img"), cover},
            {QStringLiteral("album_img"), cover},
            {QStringLiteral("album"), object.value(QStringLiteral("collectionName")).toString()},
            {QStringLiteral("timeLength"),
             object.value(QStringLiteral("trackTimeMillis")).toInt() / 1000},
            {QStringLiteral("fileName"), title + QLatin1Char('.') + extOf(QUrl(preview), QStringLiteral("m4a"))},
            {QStringLiteral("hash"), id},
            {QStringLiteral("type"), type}};
        emit resultReady(QStringLiteral("getMusicInfo"), data, source);
    });
}

void AppleMusicPlugin::getLyricInfo(const QString &hash, int duration)
{
    const int source = sourceIndex();
    const QString id = hash.trimmed();
    if (id.isEmpty()) {
        emit resultReady(QStringLiteral("getLyricInfo"),
                         QVariantMap{{QStringLiteral("info"), QVariantList{}},
                                     {QStringLiteral("translate"), QVariantList{}},
                                     {QStringLiteral("hash"), hash}},
                         source);
        return;
    }
    // Собственного API текстов нет — ищем синхронизированный LRC на LRCLIB.
    QUrl url(QStringLiteral("https://itunes.apple.com/lookup"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("id"), id);
    query.addQueryItem(QStringLiteral("country"), kCountry);
    url.setQuery(query);
    get(url, [this, id, duration, source](const QJsonObject &json) {
        const QJsonArray results = json.value(QStringLiteral("results")).toArray();
        const QJsonObject track = results.isEmpty() ? QJsonObject() : results.first().toObject();
        const QString title = track.value(QStringLiteral("trackName")).toString();
        const QString artist = track.value(QStringLiteral("artistName")).toString();
        const int seconds = track.value(QStringLiteral("trackTimeMillis")).toInt() / 1000;
        if (title.isEmpty()) {
            emit resultReady(QStringLiteral("getLyricInfo"),
                             QVariantMap{{QStringLiteral("info"), QVariantList{}},
                                         {QStringLiteral("translate"), QVariantList{}},
                                         {QStringLiteral("hash"), id}},
                             source);
            return;
        }
        LyricsFallback::fetch(m_nam, this, artist, title,
                              seconds > 0 ? seconds : duration,
                              [this, id, source](const QVariantList &lyrics) {
                                  emit resultReady(QStringLiteral("getLyricInfo"),
                                                   QVariantMap{
                                                       {QStringLiteral("info"), lyrics},
                                                       {QStringLiteral("translate"), QVariantList{}},
                                                       {QStringLiteral("hash"), id}},
                                                   source);
                              });
    });
}

void AppleMusicPlugin::getComments(const QString &hash, int page, int pageSize)
{
    Q_UNUSED(hash);
    Q_UNUSED(page);
    Q_UNUSED(pageSize);
    emit resultReady(QStringLiteral("getComments"),
                     QVariantMap{{QStringLiteral("info"), QVariantList{}},
                                 {QStringLiteral("hasMore"), false}},
                     sourceIndex());
}

void AppleMusicPlugin::getPersonalFm(int page, int pageSize)
{
    rss(QStringLiteral("getPersonalFm"), false, page, pageSize);
}

void AppleMusicPlugin::getPersonalRadar(int page, int pageSize)
{
    rss(QStringLiteral("getPersonalRadar"), false, page, pageSize);
}

void AppleMusicPlugin::getMyWave(int page, int pageSize)
{
    // Персонального потока у Apple Music нет — показываем популярные треки.
    rss(QStringLiteral("getMyWave"), false, page, pageSize);
}

void AppleMusicPlugin::getUserPlaylists(int page, int pageSize)
{
    const int source = sourceIndex();
    getUser(QStringLiteral("/v1/me/library/playlists"), pageQuery(page, pageSize),
            [this, source](const QJsonObject &json) {
                QVariantList info;
                for (const QJsonValue &value : json.value(QStringLiteral("data")).toArray()) {
                    const QJsonObject playlist = value.toObject();
                    const QJsonObject attrs = playlist.value(QStringLiteral("attributes")).toObject();
                    info << ApiCommon::song(
                        attrs.value(QStringLiteral("name")).toString(),
                        attrs.value(QStringLiteral("curatorName")).toString(),
                        artwork(attrs.value(QStringLiteral("artwork")).toObject()
                                    .value(QStringLiteral("url")).toString()),
                        playlist.value(QStringLiteral("id")).toString(),
                        attrs.value(QStringLiteral("trackCount")).toInt());
                }
                emit resultReady(QStringLiteral("getUserPlaylists"),
                                 ApiCommon::listResult(info, json), source);
            });
}

void AppleMusicPlugin::getLikedSongs(int page, int pageSize)
{
    Q_UNUSED(page);
    Q_UNUSED(pageSize);
    // Отдельного списка «лайков» веб-API Apple Music не отдаёт.
    emit resultReady(QStringLiteral("getLikedSongs"),
                     QVariantMap{{QStringLiteral("error"), -1},
                                 {QStringLiteral("message"),
                                  QStringLiteral("Apple Music: список «Мне нравится» недоступен")}},
                     sourceIndex());
}

void AppleMusicPlugin::setLike(const QString &hash, bool like)
{
    // Лайки веб-API Apple Music не поддерживает — сообщаем хосту неудачу,
    // чтобы кнопка откатилась из оптимистичного состояния.
    emit resultReady(QStringLiteral("setLike"),
                     QVariantMap{{QStringLiteral("ok"), 0},
                                 {QStringLiteral("error"), 1},
                                 {QStringLiteral("id"), hash},
                                 {QStringLiteral("like"), like}},
                     sourceIndex());
}
