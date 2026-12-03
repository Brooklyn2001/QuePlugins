// SPDX-License-Identifier: Apache-2.0
// Spotify plugin for QueMusic — нативный источник музыки (sourceIndex 4).
#include "spotifyplugin.h"

#include "ApiCommon.h"
#include "ApiHttp.h"
#include "LyricsFallback.h"

#include <QCryptographicHash>
#include <QDate>
#include <QDateTime>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSettings>
#include <QStringList>
#include <QTcpSocket>
#include <QUrl>

namespace {

const QByteArray kUa = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                       "(KHTML, like Gecko) Chrome/124.0 Safari/537.36";
const QByteArray kReferer = "https://open.spotify.com/";
const QString kApi = QStringLiteral("https://api.spotify.com");
const QString kAccounts = QStringLiteral("https://accounts.spotify.com");
// Spotify с 2025 требует loopback-redirect именно через 127.0.0.1 (не localhost).
const QString kRedirectUri = QStringLiteral("http://127.0.0.1:43821/callback");
constexpr quint16 kOAuthPort = 43821;
const QString kScopes = QStringLiteral("user-read-private user-read-email "
                                       "user-library-read user-library-modify "
                                       "playlist-read-private");
// Жанровые категории: заголовок для UI (русский), seed — поисковый запрос (английский).
const QStringList kMenuTitles{QStringLiteral("Поп"), QStringLiteral("Рок"),
                              QStringLiteral("Электроника"), QStringLiteral("Джаз"),
                              QStringLiteral("Хип-хоп"), QStringLiteral("Инди")};
const QStringList kMenuIds{QStringLiteral("pop"), QStringLiteral("rock"),
                           QStringLiteral("electronic"), QStringLiteral("jazz"),
                           QStringLiteral("hip hop"), QStringLiteral("indie")};
const QStringList kToplistNames{QStringLiteral("Spotify Global Top 50"),
                                QStringLiteral("Spotify US Top 50"),
                                QStringLiteral("Spotify Viral 50")};
const QStringList kToplists{QStringLiteral("37i9dQZEVXbMDoHDwVN2tF"),
                            QStringLiteral("37i9dQZEVXbLRQDuF5jeBp"),
                            QStringLiteral("37i9dQZEVXbLiRSasKsNU9")};

QString artistNames(const QJsonArray &artists)
{
    QStringList names;
    names.reserve(artists.size());
    for (const QJsonValue &value : artists)
        names << value.toObject().value(QStringLiteral("name")).toString();
    return names.join(QStringLiteral(" / "));
}

QUrlQuery pageQuery(int page, int pageSize)
{
    QUrlQuery query;
    const int size = qBound(1, pageSize, 50);
    query.addQueryItem(QStringLiteral("limit"), QString::number(size));
    query.addQueryItem(QStringLiteral("offset"), QString::number((qMax(1, page) - 1) * size));
    query.addQueryItem(QStringLiteral("market"), QStringLiteral("US"));
    return query;
}

// Расширение файла для скачивания берём из самого URL превью.
QString extOf(const QUrl &url, const QString &fallback)
{
    const QString suffix = QFileInfo(url.path()).suffix();
    return suffix.isEmpty() ? fallback : suffix;
}

} // namespace

SpotifyPlugin::SpotifyPlugin(QObject *parent)
    : IMusicSourcePlugin(parent), m_nam(new QNetworkAccessManager(this))
{
}

QString SpotifyPlugin::authState() const
{
    if (hasAuth())
        return QStringLiteral("ready:%1").arg(m_userId);
    return QStringLiteral("none");
}

bool SpotifyPlugin::hasAuth() const
{
    return !m_cookie.isEmpty() && !m_userId.isEmpty();
}

// Хост вызывает loadSettings перед каждым запросом (DISPATCH → syncSource),
// поэтому здесь только дешёвое сравнение с QSettings; сеть — лишь при смене cookie.
void SpotifyPlugin::loadSettings()
{
    QSettings settings;
    const QString clientId =
        settings.value(QStringLiteral("Plugins/spotify/clientId")).toString();
    const QString refresh =
        settings.value(QStringLiteral("Plugins/spotify/refreshToken")).toString();
    const QString cookie =
        settings.value(QStringLiteral("Plugins/spotify/token")).toString();
    const QString direct =
        settings.value(QStringLiteral("Plugins/spotify/directToken")).toString();
    const qint64 directExpiry =
        settings.value(QStringLiteral("Plugins/spotify/directTokenExpiry")).toLongLong();
    const bool directValid =
        !direct.isEmpty() && QDateTime::currentMSecsSinceEpoch() < directExpiry;
    if (clientId == m_clientId && refresh == m_refreshToken && cookie == m_cookie
        && direct == m_directToken) {
        return;
    }
    m_clientId = clientId;
    m_refreshToken = refresh;
    m_cookie = cookie;
    m_directToken = direct;
    m_token.clear();
    m_expiry = 0;
    m_userId.clear();
    if (directValid) {
        m_token = direct;
        m_expiry = directExpiry;
        validateToken();
    } else if (!m_refreshToken.isEmpty() || !m_cookie.isEmpty()) {
        validateToken();
    }
    emit authStateChanged();
}

QString SpotifyPlugin::getOAuthUrl() const
{
    // Шаг 1: без Client ID ведём в консоль разработчика (создать приложение).
    if (m_clientId.isEmpty())
        return QStringLiteral("https://developer.spotify.com/dashboard");
    // Шаг 2: поднимаем локальный callback и открываем страницу входа Spotify.
    return buildAuthorizeUrl();
}

QString SpotifyPlugin::buildAuthorizeUrl() const
{
    // PKCE: verifier 43-128 символов, challenge = base64url(sha256(verifier)).
    QByteArray random;
    random.reserve(48);
    for (int i = 0; i < 48; ++i)
        random.append(char(QRandomGenerator::global()->bounded(256)));
    m_pkceVerifier = QString::fromLatin1(random.toBase64(
        QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    const QByteArray challenge =
        QCryptographicHash::hash(m_pkceVerifier.toUtf8(), QCryptographicHash::Sha256)
            .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    startOAuthServer();
    QUrl url(kAccounts + QStringLiteral("/authorize"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("client_id"), m_clientId);
    q.addQueryItem(QStringLiteral("response_type"), QStringLiteral("code"));
    q.addQueryItem(QStringLiteral("redirect_uri"), kRedirectUri);
    q.addQueryItem(QStringLiteral("code_challenge_method"), QStringLiteral("S256"));
    q.addQueryItem(QStringLiteral("code_challenge"), QString::fromLatin1(challenge));
    q.addQueryItem(QStringLiteral("scope"), kScopes);
    url.setQuery(q);
    return url.toString();
}

void SpotifyPlugin::startOAuthServer() const
{
    if (m_oauthServer) {
        m_oauthServer->close();
        m_oauthServer->deleteLater();
        m_oauthServer = nullptr;
    }
    // getOAuthUrl() const — сервер и колбэки живут на non-const this.
    auto *self = const_cast<SpotifyPlugin *>(this);
    m_oauthServer = new QTcpServer(self);
    connect(m_oauthServer, &QTcpServer::newConnection, self, [self]() {
        QTcpSocket *sock = self->m_oauthServer->nextPendingConnection();
        connect(sock, &QTcpSocket::readyRead, self, [self, sock]() {
            const QByteArray req = sock->readAll();
            const int sp1 = req.indexOf(' ');
            const int sp2 = req.indexOf(' ', sp1 + 1);
            const QUrl target(QString::fromUtf8(req.mid(sp1 + 1, sp2 - sp1 - 1)));
            const QString code = QUrlQuery(target).queryItemValue(QStringLiteral("code"));
            const QByteArray html =
                "<html><body><h2>QueMusic: вход в Spotify выполнен</h2>"
                "<p>Вернитесь в плеер — это окно можно закрыть.</p></body></html>";
            sock->write("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                        "Connection: close\r\n\r\n" + html);
            sock->flush();
            sock->disconnectFromHost();
            sock->deleteLater();
            if (!code.isEmpty())
                self->exchangeCode(code);
            else
                qWarning() << "[spotify][diag] callback без code:" << target.toString();
        });
    });
    if (!m_oauthServer->listen(QHostAddress::LocalHost, kOAuthPort))
        qWarning() << "[spotify] не удалось открыть 127.0.0.1:" << kOAuthPort
                   << m_oauthServer->errorString();
}

void SpotifyPlugin::exchangeCode(const QString &code)
{
    QUrlQuery form;
    form.addQueryItem(QStringLiteral("grant_type"), QStringLiteral("authorization_code"));
    form.addQueryItem(QStringLiteral("code"), code);
    form.addQueryItem(QStringLiteral("redirect_uri"), kRedirectUri);
    form.addQueryItem(QStringLiteral("client_id"), m_clientId);
    form.addQueryItem(QStringLiteral("code_verifier"), m_pkceVerifier);
    postForm(QUrl(kAccounts + QStringLiteral("/api/token")), form,
             [this](const QJsonObject &json) { applyTokenResponse(json); });
}

void SpotifyPlugin::refreshAccessToken(const TokenCallback &done)
{
    QUrlQuery form;
    form.addQueryItem(QStringLiteral("grant_type"), QStringLiteral("refresh_token"));
    form.addQueryItem(QStringLiteral("refresh_token"), m_refreshToken);
    form.addQueryItem(QStringLiteral("client_id"), m_clientId);
    postForm(QUrl(kAccounts + QStringLiteral("/api/token")), form,
             [this, done](const QJsonObject &json) {
                 const QString access =
                     json.value(QStringLiteral("access_token")).toString();
                 if (access.isEmpty()) {
                     qWarning() << "[spotify][diag] refresh не удался:"
                                << json.value(QStringLiteral("error")).toString()
                                << json.value(QStringLiteral("error_description")).toString();
                 } else {
                     m_token = access;
                     const int expires = json.value(QStringLiteral("expires_in")).toInt(3600);
                     m_expiry = QDateTime::currentMSecsSinceEpoch() + expires * 1000LL - 60000;
                     // Spotify может ротировать refresh-token — сохраняем новый.
                     const QString refresh =
                         json.value(QStringLiteral("refresh_token")).toString();
                     if (!refresh.isEmpty()) {
                         m_refreshToken = refresh;
                         QSettings().setValue(QStringLiteral("Plugins/spotify/refreshToken"),
                                              refresh);
                     }
                 }
                 done(!access.isEmpty());
             });
}

void SpotifyPlugin::applyTokenResponse(const QJsonObject &json)
{
    const QString access = json.value(QStringLiteral("access_token")).toString();
    if (access.isEmpty()) {
        qWarning() << "[spotify][diag] OAuth ответ без токена:"
                   << json.value(QStringLiteral("error")).toString()
                   << json.value(QStringLiteral("error_description")).toString();
        return;
    }
    m_token = access;
    const int expires = json.value(QStringLiteral("expires_in")).toInt(3600);
    m_expiry = QDateTime::currentMSecsSinceEpoch() + expires * 1000LL - 60000;
    const QString refresh = json.value(QStringLiteral("refresh_token")).toString();
    if (!refresh.isEmpty()) {
        m_refreshToken = refresh;
        QSettings().setValue(QStringLiteral("Plugins/spotify/refreshToken"), refresh);
    }
    qWarning() << "[spotify][diag] OAuth: токен получен, refresh =" << !m_refreshToken.isEmpty();
    if (m_oauthServer) {
        m_oauthServer->close();
        m_oauthServer->deleteLater();
        m_oauthServer = nullptr;
    }
    validateToken();
}

void SpotifyPlugin::postForm(const QUrl &url, const QUrlQuery &form, const JsonCallback &done)
{
    ApiHttp::send(m_nam, this, "POST", url,
                  {{"Content-Type", "application/x-www-form-urlencoded"}},
                  form.toString(QUrl::FullyEncoded).toUtf8(),
                  [url, done](int status, const QByteArray &body) {
                      const QJsonObject json = QJsonDocument::fromJson(body).object();
                      if (status != 200)
                          qWarning() << "[spotify][diag] POST" << url.path() << "HTTP"
                                     << status << "тело:" << QString::fromUtf8(body).left(200);
                      done(json);
                  });
}

void SpotifyPlugin::setToken(const QString &token)
{
    const QString input = token.trimmed();
    QSettings settings;

    // 1) Redirect-URL с ?code=... — ручной фолбэк, если локальный callback не сработал.
    if (input.contains(QStringLiteral("code="))) {
        const QUrl url(input);
        const QString code = QUrlQuery(url).queryItemValue(QStringLiteral("code"));
        if (!code.isEmpty() && !m_pkceVerifier.isEmpty()) {
            exchangeCode(code);
            return;
        }
        qWarning() << "[spotify][diag] code вставлен, но PKCE-сессия не активна —"
                      " нажмите «Войти» и выполните вход в браузере";
        return;
    }
    // 2) Client ID приложения (32 hex) — шаг настройки OAuth.
    static const QRegularExpression hex32(QStringLiteral("^[0-9a-fA-F]{32}$"));
    if (hex32.match(input).hasMatch()) {
        m_clientId = input;
        settings.setValue(QStringLiteral("Plugins/spotify/clientId"), input);
        qWarning() << "[spotify] Client ID сохранён — нажмите «Войти» ещё раз,"
                      " чтобы открыть вход в браузере";
        emit authStateChanged();
        return;
    }
    // 3) Прямой access-token веб-плеера (путь без Premium, живёт ~час).
    if (input.startsWith(QStringLiteral("BQ")) && input.size() > 100) {
        m_token = input;
        m_directToken = input;
        m_expiry = QDateTime::currentMSecsSinceEpoch() + 3600 * 1000LL;
        // Глушим OAuth-refresh самодельного приложения (Spotify требует Premium
        // у владельца) и legacy sp_dc-обмен (open.spotify.com блокируется) —
        // иначе после истечения токена ensureToken уйдёт в мёртвые пути.
        m_refreshToken.clear();
        m_cookie.clear();
        settings.remove(QStringLiteral("Plugins/spotify/refreshToken"));
        settings.remove(QStringLiteral("Plugins/spotify/token"));
        // Переживает перезапуск плеера в пределах часа жизни токена.
        settings.setValue(QStringLiteral("Plugins/spotify/directToken"), input);
        settings.setValue(QStringLiteral("Plugins/spotify/directTokenExpiry"), m_expiry);
        qWarning() << "[spotify][diag] принят прямой access-token, длина =" << input.size();
        validateToken();
        return;
    }
    // 4) Legacy: cookie sp_dc (обмен через open.spotify.com; может блокироваться).
    QString cookie = input;
    const int pos = cookie.indexOf(QStringLiteral("sp_dc="));
    if (pos >= 0) {
        cookie = cookie.mid(pos + 6);
        const int semi = cookie.indexOf(QLatin1Char(';'));
        if (semi >= 0)
            cookie = cookie.left(semi);
        cookie = cookie.trimmed();
    }
    m_cookie = cookie;
    m_token.clear();
    m_expiry = 0;
    m_userId.clear();
    qWarning() << "[spotify][diag] setToken: длина cookie =" << m_cookie.size();
    if (m_cookie.isEmpty()) {
        settings.remove(QStringLiteral("Plugins/spotify/token"));
        emit authStateChanged();
        return;
    }
    settings.setValue(QStringLiteral("Plugins/spotify/token"), m_cookie);
    validateToken();
}

void SpotifyPlugin::logout()
{
    m_cookie.clear();
    m_refreshToken.clear();
    m_directToken.clear();
    m_token.clear();
    m_expiry = 0;
    m_userId.clear();
    QSettings settings;
    settings.remove(QStringLiteral("Plugins/spotify/token"));
    settings.remove(QStringLiteral("Plugins/spotify/refreshToken"));
    settings.remove(QStringLiteral("Plugins/spotify/directToken"));
    settings.remove(QStringLiteral("Plugins/spotify/directTokenExpiry"));
    // Client ID оставляем — он не секрет и нужен для повторного входа.
    emit authStateChanged();
}

void SpotifyPlugin::ensureToken(const TokenCallback &done)
{
    if (!m_token.isEmpty() && QDateTime::currentMSecsSinceEpoch() < m_expiry) {
        done(true);
        return;
    }
    // Основной путь: OAuth refresh через accounts.spotify.com (доступен из РФ).
    if (!m_refreshToken.isEmpty()) {
        m_waiters.append(done);
        if (m_tokenPending)
            return;
        m_tokenPending = true;
        refreshAccessToken([this](bool ok) {
            m_tokenPending = false;
            auto waiters = std::move(m_waiters);
            m_waiters.clear();
            for (const TokenCallback &callback : waiters)
                callback(ok);
        });
        return;
    }
    if (m_cookie.isEmpty()) {
        done(false);
        return;
    }
    m_waiters.append(done);
    if (m_tokenPending)
        return;

    m_tokenPending = true;
    const QUrl url(QStringLiteral(
        "https://open.spotify.com/get_access_token?reason=transport&productType=web_player"));
    const QByteArray cookie = "sp_dc=" + m_cookie.toUtf8();
    // Сырой get вместо getJson: при сбое нужно тело ответа (геоблокировка/WAF
    // отличаются от ошибки cookie), а getJson его отбрасывает.
    ApiHttp::get(m_nam, this, url, kUa, kReferer, cookie,
                 [this](const QByteArray &body, QNetworkReply::NetworkError error) {
                     m_tokenPending = false;
                     const QJsonObject json = QJsonDocument::fromJson(body).object();
                     // [diag] qWarning — сразу на диск; значения токенов не логируем.
                     if (error != QNetworkReply::NoError) {
                         qWarning() << "[spotify][diag] обмен sp_dc не удался:" << error
                                    << "тело:" << QString::fromUtf8(body).left(200);
                     } else {
                         qWarning() << "[spotify][diag] обмен sp_dc: accessToken ="
                                    << !json.value(QStringLiteral("accessToken")).toString().isEmpty()
                                    << "isAnonymous ="
                                    << json.value(QStringLiteral("isAnonymous")).toBool();
                     }
                     m_token = json.value(QStringLiteral("accessToken")).toString();
                     const qint64 expires =
                         json.value(QStringLiteral("accessTokenExpirationTimestampMs"))
                             .toVariant().toLongLong();
                     m_expiry = m_token.isEmpty()
                         ? 0
                         : expires > 0 ? expires - 60000
                                       : QDateTime::currentMSecsSinceEpoch() + 3000000;
                     auto waiters = std::move(m_waiters);
                     m_waiters.clear();
                     for (const TokenCallback &callback : waiters)
                         callback(!m_token.isEmpty());
                 },
                 {{"Origin", "https://open.spotify.com"}, {"Accept", "application/json"}});
}

void SpotifyPlugin::validateToken()
{
    if (m_validating)
        return;
    m_validating = true;
    ensureToken([this](bool ok) {
        if (!ok) {
            m_validating = false;
            m_userId.clear();
            emit authStateChanged();
            return;
        }
        get(QStringLiteral("/v1/me"), {}, [this](const QJsonObject &json) {
            m_validating = false;
            m_userId = json.value(QStringLiteral("id")).toString();
            qWarning() << "[spotify][diag] /v1/me: userId =" << m_userId
                       << "error ="
                       << json.value(QStringLiteral("error")).toObject()
                              .value(QStringLiteral("message")).toString();
            emit authStateChanged();
        });
    });
}

void SpotifyPlugin::get(const QString &path, const QUrlQuery &query, const JsonCallback &done)
{
    ensureToken([this, path, query, done](bool ok) {
        if (!ok) {
            done(QJsonObject{{QStringLiteral("error"), -1},
                             {QStringLiteral("message"),
                              QStringLiteral("Spotify: вход не выполнен или токен истёк — вставьте access-token (BQ...) из DevTools веб-плеера")}});
            return;
        }
        QUrl url(kApi + path);
        if (!query.isEmpty())
            url.setQuery(query);
        // Сырой get: при сбое логируем тело (JSON-ошибка Spotify и HTML-заглушка
        // CDN выглядят по-разному, getJson тело отбрасывает).
        ApiHttp::get(m_nam, this, url, kUa, kReferer, {},
                     [this, path, done](const QByteArray &body,
                                        QNetworkReply::NetworkError error) {
                         const QJsonObject json = QJsonDocument::fromJson(body).object();
                         if (error != QNetworkReply::NoError)
                             qWarning() << "[spotify][diag] GET" << path << "сбой:" << error
                                        << "тело:" << QString::fromUtf8(body).left(250);
                         if (json.value(QStringLiteral("error")).toObject()
                                 .value(QStringLiteral("status")).toInt() == 401) {
                             m_expiry = 0; // протухший токен — обновим при следующем запросе
                         }
                         done(json);
                     },
                     {{"Authorization", "Bearer " + m_token.toUtf8()},
                      {"Origin", "https://open.spotify.com"},
                      {"Accept", "application/json"}});
    });
}

QString SpotifyPlugin::imageOf(const QJsonObject &object)
{
    const QJsonArray images = object.value(QStringLiteral("images")).toArray();
    return images.isEmpty() ? QString()
                            : images.first().toObject().value(QStringLiteral("url")).toString();
}

QVariantMap SpotifyPlugin::track(const QJsonObject &object)
{
    const QString id = object.value(QStringLiteral("id")).toString();
    const QString title = object.value(QStringLiteral("name")).toString();
    if (id.isEmpty() || title.isEmpty())
        return {};

    const QJsonObject albumObject = object.value(QStringLiteral("album")).toObject();
    // Играбельно только превью: нет preview_url → трек помечаем платным (VIP-бейдж).
    const bool preview = !object.value(QStringLiteral("preview_url")).toString().isEmpty();
    QVariantMap item = ApiCommon::song(
        title, artistNames(object.value(QStringLiteral("artists")).toArray()),
        imageOf(albumObject), id,
        object.value(QStringLiteral("duration_ms")).toInt() / 1000,
        albumObject.value(QStringLiteral("name")).toString(),
        id, id, preview ? ApiCommon::kPaytypeFree : ApiCommon::kPaytypePaid);
    item.insert(QStringLiteral("id"), id);
    return item;
}

QVariantMap SpotifyPlugin::playlist(const QJsonObject &object)
{
    const QString id = object.value(QStringLiteral("id")).toString();
    const QString title = object.value(QStringLiteral("name")).toString();
    if (id.isEmpty() || title.isEmpty())
        return {};

    // duration = число треков — так карточки плейлистов показывает UI хоста
    // (конвенция Яндекс-плагина), album = описание/владелец для подзаголовка.
    QVariantMap item = ApiCommon::song(
        title, object.value(QStringLiteral("owner")).toObject()
                   .value(QStringLiteral("display_name")).toString(),
        imageOf(object), id,
        object.value(QStringLiteral("tracks")).toObject().value(QStringLiteral("total")).toInt(),
        object.value(QStringLiteral("description")).toString(), id, id, 0);
    item.insert(QStringLiteral("id"), id);
    item.insert(QStringLiteral("tagid"), id);
    return item;
}

QVariantMap SpotifyPlugin::album(const QJsonObject &object)
{
    const QString id = object.value(QStringLiteral("id")).toString();
    const QString title = object.value(QStringLiteral("name")).toString();
    if (id.isEmpty() || title.isEmpty())
        return {};

    // Префикс "album:" отличает альбом от плейлиста при загрузке треков.
    const QString hash = QStringLiteral("album:") + id;
    QVariantMap item = ApiCommon::song(
        title, artistNames(object.value(QStringLiteral("artists")).toArray()),
        imageOf(object), hash, 0,
        object.value(QStringLiteral("release_date")).toString(), hash, hash);
    item.insert(QStringLiteral("id"), hash);
    item.insert(QStringLiteral("tagid"), id);
    return item;
}

QVariantMap SpotifyPlugin::artist(const QJsonObject &object)
{
    const QString id = object.value(QStringLiteral("id")).toString();
    const QString name = object.value(QStringLiteral("name")).toString();
    if (id.isEmpty() || name.isEmpty())
        return {};

    QVariantMap item = ApiCommon::song(name, QString(), imageOf(object), id);
    item.insert(QStringLiteral("id"), id);
    return item;
}

void SpotifyPlugin::search(const QString &keyword, int type, int page, int pageSize,
                           const QString &action)
{
    const int source = sourceIndex();
    if (keyword.trimmed().isEmpty()) {
        emit resultReady(action, ApiCommon::listResult({}), source);
        return;
    }
    QUrlQuery query = pageQuery(page, pageSize);
    query.addQueryItem(QStringLiteral("q"), keyword);
    query.addQueryItem(QStringLiteral("type"),
                       type == 1 ? QStringLiteral("playlist")
                                 : type == 2 ? QStringLiteral("album") : QStringLiteral("track"));
    get(QStringLiteral("/v1/search"), query,
        [this, type, action, source](const QJsonObject &json) {
            const QString key = type == 1 ? QStringLiteral("playlists")
                                          : type == 2 ? QStringLiteral("albums")
                                                      : QStringLiteral("tracks");
            const QJsonArray items =
                json.value(key).toObject().value(QStringLiteral("items")).toArray();
            QVariantList info;
            info.reserve(items.size());
            for (const QJsonValue &value : items) {
                const QVariantMap item = type == 1 ? playlist(value.toObject())
                                                   : type == 2 ? album(value.toObject())
                                                               : track(value.toObject());
                if (!item.isEmpty())
                    info << item;
            }
            emit resultReady(action, ApiCommon::listResult(info, json), source);
        });
}

void SpotifyPlugin::searchSongs(const QString &keyword, int type, int page, int pageSize)
{
    // type 3 = поиск текстов — у Spotify нет API текстов, отдаём пустой список.
    if (type == 3) {
        emit resultReady(QStringLiteral("searchSongs"), ApiCommon::listResult({}), sourceIndex());
        return;
    }
    search(keyword, type, page, pageSize, QStringLiteral("searchSongs"));
}

void SpotifyPlugin::getPlaylistMenu(int type)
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

void SpotifyPlugin::getMusicPlaylists(const QString &tagid, int page, int pageSize)
{
    search(tagid.isEmpty() ? QStringLiteral("Top 50") : tagid, 1, page, pageSize,
           QStringLiteral("getMusicPlaylists"));
}

void SpotifyPlugin::playlistTracks(const QString &id, int page, int pageSize,
                                   const QString &action)
{
    const int source = sourceIndex();
    if (id.isEmpty()) {
        emit resultReady(action, ApiCommon::listResult({}), source);
        return;
    }
    QUrlQuery query = pageQuery(page, pageSize);
    const bool album = id.startsWith(QStringLiteral("album:"));
    const QString path = album
        ? QStringLiteral("/v1/albums/")
              + QString::fromUtf8(QUrl::toPercentEncoding(id.mid(6))) + QStringLiteral("/tracks")
        : QStringLiteral("/v1/playlists/")
              + QString::fromUtf8(QUrl::toPercentEncoding(id)) + QStringLiteral("/tracks");
    get(path, query, [this, action, source](const QJsonObject &json) {
        const QJsonArray items = json.value(QStringLiteral("items")).toArray();
        QVariantList info;
        info.reserve(items.size());
        for (const QJsonValue &value : items) {
            const QVariantMap item =
                track(value.toObject().value(QStringLiteral("track")).toObject());
            if (!item.isEmpty())
                info << item;
        }
        emit resultReady(action, ApiCommon::listResult(info, json), source);
    });
}

void SpotifyPlugin::getPlaylistSongs(const QString &listid, int page, int pageSize)
{
    playlistTracks(listid, page, pageSize, QStringLiteral("getPlaylistSongs"));
}

void SpotifyPlugin::recommendations(int page, int pageSize, const QString &action)
{
    const int source = sourceIndex();
    // Эндпоинт рекомендаций отдаёт одну страницу — дальше пустой список.
    if (page > 1) {
        emit resultReady(action, ApiCommon::listResult({}), source);
        return;
    }
    QUrlQuery query = pageQuery(1, pageSize);
    query.addQueryItem(QStringLiteral("seed_genres"), QStringLiteral("pop"));
    get(QStringLiteral("/v1/recommendations"), query,
        [this, action, source](const QJsonObject &json) {
            const QJsonArray tracks = json.value(QStringLiteral("tracks")).toArray();
            QVariantList info;
            info.reserve(tracks.size());
            for (const QJsonValue &value : tracks) {
                const QVariantMap item = track(value.toObject());
                if (!item.isEmpty())
                    info << item;
            }
            emit resultReady(action, ApiCommon::listResult(info, json), source);
        });
}

void SpotifyPlugin::getRecommendSongs(int page, int pageSize)
{
    recommendations(page, pageSize, QStringLiteral("getRecommendSongs"));
}

void SpotifyPlugin::getHotPlaylistMenu(int type)
{
    Q_UNUSED(type);
    // HomePage читает у категорий поле tagid (конвенция Яндекс-плагина).
    emit resultReady(QStringLiteral("getHotPlaylistMenu"),
                     ApiCommon::listResult({QVariantMap{
                         {QStringLiteral("title"), QStringLiteral("Популярное")},
                         {QStringLiteral("tagid"), QStringLiteral("Top 50")},
                         {QStringLiteral("cover"), QString()}}}),
                     sourceIndex());
}

void SpotifyPlugin::getHotPlaylists(int page, int pageSize)
{
    search(QStringLiteral("Top 50"), 1, page, pageSize, QStringLiteral("getHotPlaylists"));
}

void SpotifyPlugin::getNewSongs(int type, int page, int pageSize)
{
    Q_UNUSED(type);
    search(QStringLiteral("year:%1").arg(QDate::currentDate().year()), 0, page, pageSize,
           QStringLiteral("getNewSongs"));
}

void SpotifyPlugin::getAllToplist()
{
    QVariantList info;
    info.reserve(kToplistNames.size());
    for (int i = 0; i < kToplistNames.size(); ++i)
        info << ApiCommon::song(kToplistNames.at(i), QStringLiteral("Spotify"), QString(),
                                QString::number(i));
    emit resultReady(QStringLiteral("getAllToplist"), ApiCommon::listResult(info), sourceIndex());
}

void SpotifyPlugin::getMusicToplist(int page, int pageSize, int rankid)
{
    if (rankid < 0 || rankid >= kToplists.size()) {
        emit resultReady(QStringLiteral("getMusicToplist"), ApiCommon::listResult({}),
                         sourceIndex());
        return;
    }
    playlistTracks(kToplists.at(rankid), page, pageSize, QStringLiteral("getMusicToplist"));
}

void SpotifyPlugin::getHotSingers(int page, int pageSize)
{
    QUrlQuery query = pageQuery(page, pageSize);
    query.addQueryItem(QStringLiteral("q"), QStringLiteral("pop"));
    query.addQueryItem(QStringLiteral("type"), QStringLiteral("artist"));
    const int source = sourceIndex();
    get(QStringLiteral("/v1/search"), query, [this, source](const QJsonObject &json) {
        const QJsonArray artists =
            json.value(QStringLiteral("artists")).toObject()
                .value(QStringLiteral("items")).toArray();
        QVariantList info;
        info.reserve(artists.size());
        for (const QJsonValue &value : artists) {
            const QVariantMap item = artist(value.toObject());
            if (!item.isEmpty())
                info << item;
        }
        emit resultReady(QStringLiteral("getHotSingers"), ApiCommon::listResult(info, json),
                         source);
    });
}

void SpotifyPlugin::getSingerCategory(int area, int page, int pageSize)
{
    Q_UNUSED(area);
    getHotSingers(page, pageSize);
}

void SpotifyPlugin::getSingerSongs(const QString &singerid, int page, int pageSize)
{
    const int source = sourceIndex();
    if (singerid.isEmpty()) {
        emit resultReady(QStringLiteral("getSingerSongs"), ApiCommon::listResult({}), source);
        return;
    }
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("market"), QStringLiteral("US"));
    get(QStringLiteral("/v1/artists/")
            + QString::fromUtf8(QUrl::toPercentEncoding(singerid)) + QStringLiteral("/top-tracks"),
        query, [this, page, pageSize, source](const QJsonObject &json) {
            const int size = qBound(1, pageSize, 50);
            const int start = (qMax(1, page) - 1) * size;
            const QJsonArray tracks = json.value(QStringLiteral("tracks")).toArray();
            QVariantList info;
            info.reserve(size);
            for (int i = start; i < tracks.size() && i < start + size; ++i) {
                const QVariantMap item = track(tracks.at(i).toObject());
                if (!item.isEmpty())
                    info << item;
            }
            emit resultReady(QStringLiteral("getSingerSongs"), ApiCommon::listResult(info, json),
                             source);
        });
}

void SpotifyPlugin::getMusicInfo(const QString &hash, int type)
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
    get(QStringLiteral("/v1/tracks/") + QString::fromUtf8(QUrl::toPercentEncoding(id)), {},
        [this, id, type, source](const QJsonObject &json) {
            const QString preview = json.value(QStringLiteral("preview_url")).toString();
            if (preview.isEmpty()) {
                // Полных треков Spotify не отдаёт; без превью играть нечего.
                emit resultReady(QStringLiteral("getMusicInfo"),
                                 QVariantMap{{QStringLiteral("error"), -1},
                                             {QStringLiteral("message"),
                                              QStringLiteral("Spotify: для трека нет 30-секундного превью")},
                                             {QStringLiteral("hash"), id},
                                             {QStringLiteral("type"), type}},
                                 source);
                return;
            }
            const QJsonObject albumObject = json.value(QStringLiteral("album")).toObject();
            const QString title = json.value(QStringLiteral("name")).toString();
            const QString cover = imageOf(albumObject);
            QVariantMap data{
                {QStringLiteral("url"), preview},
                {QStringLiteral("backup_url"), preview},
                {QStringLiteral("songName"), title},
                {QStringLiteral("author_name"),
                 artistNames(json.value(QStringLiteral("artists")).toArray())},
                {QStringLiteral("singer_img"), cover},
                {QStringLiteral("album_img"), cover},
                {QStringLiteral("album"), albumObject.value(QStringLiteral("name")).toString()},
                {QStringLiteral("timeLength"),
                 json.value(QStringLiteral("duration_ms")).toInt() / 1000},
                {QStringLiteral("fileName"), title + QLatin1Char('.') + extOf(QUrl(preview), QStringLiteral("mp3"))},
                {QStringLiteral("hash"), id},
                {QStringLiteral("type"), type}};
            emit resultReady(QStringLiteral("getMusicInfo"), data, source);
        });
}

void SpotifyPlugin::getLyricInfo(const QString &hash, int duration)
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
    get(QStringLiteral("/v1/tracks/") + QString::fromUtf8(QUrl::toPercentEncoding(id)), {},
        [this, id, duration, source](const QJsonObject &json) {
            const QString title = json.value(QStringLiteral("name")).toString();
            const QJsonArray artists = json.value(QStringLiteral("artists")).toArray();
            const QString artist = artists.isEmpty()
                ? QString()
                : artists.first().toObject().value(QStringLiteral("name")).toString();
            const int seconds = json.value(QStringLiteral("duration_ms")).toInt() / 1000;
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

void SpotifyPlugin::getComments(const QString &hash, int page, int pageSize)
{
    Q_UNUSED(hash);
    Q_UNUSED(page);
    Q_UNUSED(pageSize);
    emit resultReady(QStringLiteral("getComments"),
                     QVariantMap{{QStringLiteral("info"), QVariantList{}},
                                 {QStringLiteral("hasMore"), false}},
                     sourceIndex());
}

void SpotifyPlugin::getPersonalFm(int page, int pageSize)
{
    recommendations(page, pageSize, QStringLiteral("getPersonalFm"));
}

void SpotifyPlugin::getPersonalRadar(int page, int pageSize)
{
    recommendations(page, pageSize, QStringLiteral("getPersonalRadar"));
}

void SpotifyPlugin::getMyWave(int page, int pageSize)
{
    // Аналога «Моей волны» у Spotify нет — показываем рекомендации.
    recommendations(page, pageSize, QStringLiteral("getMyWave"));
}

void SpotifyPlugin::getUserPlaylists(int page, int pageSize)
{
    const int source = sourceIndex();
    get(QStringLiteral("/me/playlists"), pageQuery(page, pageSize),
        [this, source](const QJsonObject &json) {
            QVariantList info;
            for (const QJsonValue &value : json.value(QStringLiteral("items")).toArray()) {
                const QJsonObject playlist = value.toObject();
                info << ApiCommon::song(
                    playlist.value(QStringLiteral("name")).toString(),
                    playlist.value(QStringLiteral("owner")).toObject()
                        .value(QStringLiteral("display_name")).toString(),
                    imageOf(playlist), playlist.value(QStringLiteral("id")).toString(),
                    playlist.value(QStringLiteral("tracks")).toObject()
                        .value(QStringLiteral("total")).toInt());
            }
            emit resultReady(QStringLiteral("getUserPlaylists"),
                             ApiCommon::listResult(info, json), source);
        });
}

void SpotifyPlugin::getLikedSongs(int page, int pageSize)
{
    const int source = sourceIndex();
    get(QStringLiteral("/me/tracks"), pageQuery(page, pageSize),
        [this, source](const QJsonObject &json) {
            QVariantList info;
            for (const QJsonValue &value : json.value(QStringLiteral("items")).toArray()) {
                const QVariantMap item =
                    track(value.toObject().value(QStringLiteral("track")).toObject());
                if (!item.isEmpty())
                    info << item;
            }
            emit resultReady(QStringLiteral("getLikedSongs"),
                             ApiCommon::listResult(info, json), source);
        });
}

// Лайк = сохранение трека в медиатеку Spotify (PUT /me/tracks), дизлайк = DELETE.
// Токен веб-плеера (sp_dc) обладает нужными правами user-library-modify.
void SpotifyPlugin::setLike(const QString &hash, bool like)
{
    const int source = sourceIndex();
    const QString id = hash.trimmed();
    const auto emitResult = [this, source, hash, like](bool ok) {
        emit resultReady(QStringLiteral("setLike"),
                         QVariantMap{{QStringLiteral("ok"), ok ? 1 : 0},
                                     {QStringLiteral("error"), ok ? 0 : 1},
                                     {QStringLiteral("id"), hash},
                                     {QStringLiteral("like"), like}},
                         source);
    };
    if (id.isEmpty()) {
        emitResult(false);
        return;
    }
    ensureToken([this, id, like, emitResult](bool ok) {
        if (!ok) {
            emitResult(false);
            return;
        }
        QUrl url(kApi + QStringLiteral("/v1/me/tracks"));
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("ids"), id);
        url.setQuery(query);
        ApiHttp::send(m_nam, this, like ? QByteArray("PUT") : QByteArray("DELETE"), url,
                      {{"Authorization", "Bearer " + m_token.toUtf8()},
                       {"Origin", "https://open.spotify.com"}},
                      {}, [emitResult](int status, const QByteArray &) {
                          emitResult(status == 200 || status == 201 || status == 204);
                      });
    });
}
