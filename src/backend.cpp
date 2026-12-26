#include "backend.h"

#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>

namespace {

constexpr int kDefaultFontSize = 20;
constexpr int kMinFontSize = 13;
constexpr int kMaxFontSize = 34;
constexpr qint64 kQueueCacheTtlSeconds = 900; // 15 minutes; R triggers fast delta sync
constexpr int kMultiPagePaceMs = 250;

QString hostLabel(const QUrl &url) {
    QString host = url.host();
    if (host.startsWith(QLatin1String("www.")))
        host = host.mid(4);
    return host.isEmpty() ? url.toString() : host;
}

bool isValidQueueLocation(const QString &loc) {
    return loc == QLatin1String("new") || loc == QLatin1String("later")
        || loc == QLatin1String("shortlist") || loc == QLatin1String("feed");
}

QString sanitizeCssColor(const QString &raw) {
    const QString s = raw.trimmed();
    static const QRegularExpression hexRe(QStringLiteral("^#(?:[0-9a-fA-F]{3}|[0-9a-fA-F]{6}|[0-9a-fA-F]{8})$"));
    static const QRegularExpression rgbRe(QStringLiteral("^rgba?\\(\\s*[0-9]{1,3}\\s*,\\s*[0-9]{1,3}\\s*,\\s*[0-9]{1,3}(?:\\s*,\\s*(?:0|1|0?\\.[0-9]+))?\\s*\\)$"));
    if (hexRe.match(s).hasMatch() || rgbRe.match(s).hasMatch())
        return s;
    return {};
}

} // namespace

Backend::Backend(std::unique_ptr<twoup::SecretStore> secretStore,
                 const QString &settingsPath,
                 HttpRequester requester,
                 const QString &cacheDir,
                 QObject *parent)
    : QObject(parent),
      m_secretStore(secretStore ? std::move(secretStore) : twoup::createLibSecretStore()),
      m_settings(settingsPath.isEmpty()
                     ? std::make_unique<QSettings>(QStringLiteral("twoup"), QStringLiteral("twoup"))
                     : std::make_unique<QSettings>(settingsPath, QSettings::IniFormat)),
      m_requester(std::move(requester)),
      m_cacheDir(cacheDir.isEmpty()
                     ? QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                     : cacheDir) {
    m_queueTimer.setSingleShot(true);

    const QString savedLoc = m_settings->value(QStringLiteral("queueLocation")).toString();
    if (isValidQueueLocation(savedLoc))
        m_queueLocation = savedLoc;

    m_oldestFirst = m_settings->value(QStringLiteral("oldestFirst"), false).toBool();

    const QString savedTheme = m_settings->value(QStringLiteral("readingTheme")).toString();
    if (savedTheme == QLatin1String("omarchy") || savedTheme == QLatin1String("paper")
        || savedTheme == QLatin1String("sepia") || savedTheme == QLatin1String("dark")) {
        m_readingTheme = savedTheme;
    }

    const QString savedFont = m_settings->value(QStringLiteral("readingFont")).toString();
    if (savedFont == QLatin1String("serif") || savedFont == QLatin1String("sans"))
        m_readingFont = savedFont;

    const int savedSize = m_settings->value(QStringLiteral("fontSize"), kDefaultFontSize).toInt();
    m_fontSize = std::clamp(savedSize, kMinFontSize, kMaxFontSize);

    if (!m_secretStore->loadToken().trimmed().isEmpty())
        loadDiskCache();
}

bool Backend::oldestNext() const {
    const auto it = m_queuePickers.constFind(m_queueLocation);
    return it != m_queuePickers.constEnd() && it->oldestNext();
}

QString Backend::extractorScript() const {
    return readResource(QStringLiteral(":/Readability.js")) + QLatin1Char('\n')
        + readResource(QStringLiteral(":/extract.js")) + QLatin1String("\ntrue;");
}

QString Backend::readResource(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

QString Backend::cacheFilePath() const {
    return m_cacheDir.isEmpty() ? QString() : m_cacheDir + QStringLiteral("/queues.json");
}

void Backend::loadDiskCache() {
    const QString path = cacheFilePath();
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject())
        return;
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("version")).toInt() != 1)
        return;
    const QJsonObject queues = root.value(QStringLiteral("queues")).toObject();
    for (auto it = queues.begin(); it != queues.end(); ++it) {
        if (!isValidQueueLocation(it.key()) || !it.value().isObject())
            continue;
        const QJsonObject entry = it.value().toObject();
        const QDateTime syncedAt = QDateTime::fromString(entry.value(QStringLiteral("syncedAt")).toString(), Qt::ISODate);
        if (!syncedAt.isValid())
            continue;
        QList<QVariantMap> items;
        for (const QJsonValue &v : entry.value(QStringLiteral("items")).toArray()) {
            if (v.isObject())
                items.append(v.toObject().toVariantMap());
        }
        m_queueCache.insert(it.key(), QueueCache{twoup::sortNewestFirst(std::move(items)), syncedAt.toUTC()});
    }
}

void Backend::saveDiskCache() const {
    const QString path = cacheFilePath();
    if (path.isEmpty())
        return;
    QDir().mkpath(m_cacheDir);

    QJsonObject queues;
    for (auto it = m_queueCache.constBegin(); it != m_queueCache.constEnd(); ++it) {
        QJsonArray arr;
        for (const QVariantMap &item : it.value().items)
            arr.append(QJsonObject::fromVariantMap(item));
        QJsonObject entry;
        entry.insert(QStringLiteral("syncedAt"), it.value().fetchedAt.toUTC().toString(Qt::ISODate));
        entry.insert(QStringLiteral("items"), arr);
        queues.insert(it.key(), entry);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("queues"), queues);

    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
        file.commit();
    }
}

void Backend::clearDiskCache() const {
    const QString path = cacheFilePath();
    if (!path.isEmpty())
        QFile::remove(path);
}

void Backend::savePrefs() {
    m_settings->setValue(QStringLiteral("queueLocation"), m_queueLocation);
    m_settings->setValue(QStringLiteral("oldestFirst"), m_oldestFirst);
    m_settings->setValue(QStringLiteral("readingTheme"), m_readingTheme);
    m_settings->setValue(QStringLiteral("readingFont"), m_readingFont);
    m_settings->setValue(QStringLiteral("fontSize"), m_fontSize);
    m_settings->sync();
}

void Backend::init() {
    serveQueue(false);
}

void Backend::cancelActiveQueueWork() {
    ++m_queueGeneration;
    m_queueTimer.stop();
    m_queueTimer.disconnect(this);
    m_activeBootstrap.reset();
    m_activeDelta.reset();
    if (m_activeListReply) {
        m_activeListReply->abort();
        m_activeListReply = nullptr;
    }
}

void Backend::performRequest(const QUrl &url, const QString &method, const QJsonObject &body,
                             const QString &token, HttpCallback cb, bool isListRequest) {
    if (m_requester) {
        m_requester(url, method, body, token, std::move(cb));
        return;
    }

    QNetworkRequest request(url);
    request.setRawHeader("Authorization", QByteArray("Token ") + token.toUtf8());
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("TwoUp/0.1 (Linux; Omarchy)"));

    QNetworkReply *reply = nullptr;
    if (method == QLatin1String("PATCH")) {
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        const QByteArray payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
        reply = m_network.sendCustomRequest(request, "PATCH", payload);
    } else {
        reply = m_network.get(request);
    }

    if (isListRequest)
        m_activeListReply = reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply, isListRequest, cb = std::move(cb)]() {
        if (isListRequest && m_activeListReply == reply)
            m_activeListReply = nullptr;
        reply->deleteLater();
        if (reply->error() == QNetworkReply::OperationCanceledError)
            return;

        HttpResponse out;
        out.statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

        if (reply->error() != QNetworkReply::NoError && out.statusCode == 0) {
            out.error = reply->errorString();
            cb(out);
            return;
        }
        if (out.statusCode == 401 || out.statusCode == 403) {
            out.error = tr("Readwise rejected the token. Reconnect with a fresh one.");
            cb(out);
            return;
        }
        if (out.statusCode == 429) {
            bool ok = false;
            const int delay = reply->rawHeader("Retry-After").toInt(&ok);
            out.retryAfterSeconds = ok && delay > 0 ? delay : 60;
            out.error = tr("Readwise is busy. Try again in %1 seconds.").arg(out.retryAfterSeconds);
            cb(out);
            return;
        }
        if (out.statusCode < 200 || out.statusCode >= 300) {
            out.error = tr("Readwise returned HTTP %1.").arg(out.statusCode);
            cb(out);
            return;
        }

        const QByteArray data = reply->readAll();
        if (!data.isEmpty()) {
            const QJsonDocument doc = QJsonDocument::fromJson(data);
            if (doc.isObject())
                out.json = doc.object();
        }
        cb(out);
    });
}

void Backend::connectReadwise(const QString &rawToken) {
    const QString key = rawToken.trimmed();
    if (key.isEmpty())
        return;

    const auto url = twoup::readwiseEndpointUrl(QStringLiteral("/api/v2/auth/"));
    if (!url) {
        m_tokenError = tr("Invalid Readwise auth endpoint.");
        emit queueChanged();
        return;
    }

    m_tokenError.clear();
    m_queueError.clear();
    emit queueChanged();

    performRequest(*url, QStringLiteral("GET"), {}, key, [this, key](const HttpResponse &res) {
        if (!res.error.isEmpty()) {
            m_connected = false;
            m_queueState = QStringLiteral("needsToken");
            m_tokenError = res.error;
            emit queueChanged();
            return;
        }
        QString storeError;
        if (!m_secretStore->saveToken(key, &storeError)) {
            m_connected = false;
            m_queueState = QStringLiteral("needsToken");
            m_tokenError = storeError.isEmpty()
                ? tr("Couldn't save the token to your desktop keyring.")
                : storeError;
            emit queueChanged();
            return;
        }
        cancelActiveQueueWork();
        m_connected = true;
        m_tokenError.clear();
        m_queueCache.clear();
        clearDiskCache();
        m_queuePickers.clear();
        serveQueue(true);
    });
}

void Backend::disconnectReadwise() {
    cancelActiveQueueWork();
    m_secretStore->clearToken();
    m_connected = false;
    m_queueCache.clear();
    clearDiskCache();
    m_queuePickers.clear();
    m_visibleItems.clear();
    m_queueState = QStringLiteral("needsToken");
    m_queueComplete = false;
    m_queueProgress.clear();
    m_queueError.clear();
    m_queueNotice.clear();
    m_tokenError.clear();
    emit queueChanged();
}

void Backend::selectLocation(const QString &location) {
    if (!isValidQueueLocation(location))
        return;
    if (m_queueLocation != location) {
        // Stop any other tab's pagination so only the visible tab consumes
        // Readwise's 20 req/min /api/v3/list/ budget.
        cancelActiveQueueWork();
        m_queueLocation = location;
        m_queueNotice.clear();
        savePrefs();
    }
    serveQueue(false);
}

void Backend::refreshQueue() {
    m_queueNotice.clear();
    serveQueue(true);
}

void Backend::toggleSortOrder() {
    m_oldestFirst = !m_oldestFirst;
    savePrefs();
    syncVisibleQueue(m_queueError);
}

void Backend::serveQueue(bool force) {
    const QString location = m_queueLocation;
    if (!force && ((m_activeBootstrap && m_activeBootstrap->location() == location) || m_activeDelta)) {
        syncVisibleQueue();
        return;
    }

    const QString key = m_secretStore->loadToken().trimmed();
    if (key.isEmpty()) {
        cancelActiveQueueWork();
        m_connected = false;
        m_queueState = QStringLiteral("needsToken");
        m_queueComplete = false;
        m_visibleItems.clear();
        m_queueProgress.clear();
        m_queueError.clear();
        emit queueChanged();
        return;
    }
    m_connected = true;

    const auto cachedIt = m_queueCache.constFind(location);
    if (cachedIt != m_queueCache.constEnd()) {
        const qint64 age = cachedIt->fetchedAt.secsTo(QDateTime::currentDateTimeUtc());
        if (!force && age < kQueueCacheTtlSeconds) {
            syncVisibleQueue();
            return;
        }
        // Incremental delta sync: fetch only documents updated since last sync
        // across all locations (typically 1 request instead of 15+ pages).
        cancelActiveQueueWork();
        const int gen = m_queueGeneration;
        const QString since = cachedIt->fetchedAt.toUTC().addSecs(-5).toString(Qt::ISODate);
        m_activeDelta = std::make_shared<twoup::DeltaPages>(since);
        syncVisibleQueue();
        fetchDeltaPage(key, m_activeDelta, gen);
        return;
    }

    cancelActiveQueueWork();
    const int gen = m_queueGeneration;
    m_activeBootstrap = std::make_shared<twoup::QueuePages>(location);
    syncVisibleQueue();
    fetchBootstrapPage(location, key, m_activeBootstrap, gen);
}

void Backend::fetchBootstrapPage(const QString &location, const QString &token,
                                 const std::shared_ptr<twoup::QueuePages> &load, int generation) {
    const auto queryItems = twoup::readwiseQueueQueryItems(location, load->cursor(), load->updatedAfter());
    const auto url = twoup::readwiseEndpointUrl(QStringLiteral("/api/v3/list/"), queryItems);
    if (!url) {
        if (m_queueGeneration == generation) {
            m_activeBootstrap.reset();
            syncVisibleQueue(tr("Invalid Readwise queue request."));
        }
        return;
    }

    performRequest(*url, QStringLiteral("GET"), {}, token,
                   [this, location, token, load, generation](const HttpResponse &res) {
        if (m_queueGeneration != generation || m_activeBootstrap != load)
            return;

        if (!res.error.isEmpty()) {
            if (res.retryAfterSeconds > 0) {
                load->waitMessage = tr("Readwise is busy. Resuming in %1 seconds…").arg(res.retryAfterSeconds);
                syncVisibleQueue();
                m_queueTimer.disconnect(this);
                connect(&m_queueTimer, &QTimer::timeout, this, [this, location, token, load, generation]() {
                    if (m_queueGeneration != generation || m_activeBootstrap != load)
                        return;
                    fetchBootstrapPage(location, token, load, generation);
                });
                m_queueTimer.start(res.retryAfterSeconds * 1000);
                return;
            }
            m_activeBootstrap.reset();
            syncVisibleQueue(res.error);
            return;
        }

        const auto err = load->append(res.json);
        if (err != twoup::QueuePages::Error::None) {
            m_activeBootstrap.reset();
            syncVisibleQueue(tr("Readwise returned an incomplete list. Refresh to try again."));
            return;
        }

        if (load->hasMore()) {
            load->waitMessage.clear();
            syncVisibleQueue();
            if (!m_requester && load->pagesFetched() >= 3) {
                m_queueTimer.disconnect(this);
                connect(&m_queueTimer, &QTimer::timeout, this, [this, location, token, load, generation]() {
                    if (m_queueGeneration != generation || m_activeBootstrap != load)
                        return;
                    fetchBootstrapPage(location, token, load, generation);
                });
                m_queueTimer.start(kMultiPagePaceMs);
            } else {
                fetchBootstrapPage(location, token, load, generation);
            }
            return;
        }

        m_queueCache.insert(location, QueueCache{load->newestFirst(), QDateTime::currentDateTimeUtc()});
        m_activeBootstrap.reset();
        saveDiskCache();
        syncVisibleQueue();
    }, true);
}

void Backend::fetchDeltaPage(const QString &token, const std::shared_ptr<twoup::DeltaPages> &delta,
                             int generation) {
    const auto queryItems = twoup::readwiseQueueQueryItems({}, delta->cursor(), delta->updatedAfter());
    const auto url = twoup::readwiseEndpointUrl(QStringLiteral("/api/v3/list/"), queryItems);
    if (!url) {
        if (m_queueGeneration == generation) {
            m_activeDelta.reset();
            syncVisibleQueue(tr("Invalid Readwise queue request."));
        }
        return;
    }

    performRequest(*url, QStringLiteral("GET"), {}, token,
                   [this, token, delta, generation](const HttpResponse &res) {
        if (m_queueGeneration != generation || m_activeDelta != delta)
            return;

        if (!res.error.isEmpty()) {
            if (res.retryAfterSeconds > 0) {
                delta->waitMessage = tr("Readwise is busy. Resuming in %1 seconds…").arg(res.retryAfterSeconds);
                syncVisibleQueue();
                m_queueTimer.disconnect(this);
                connect(&m_queueTimer, &QTimer::timeout, this, [this, token, delta, generation]() {
                    if (m_queueGeneration != generation || m_activeDelta != delta)
                        return;
                    fetchDeltaPage(token, delta, generation);
                });
                m_queueTimer.start(res.retryAfterSeconds * 1000);
                return;
            }
            m_activeDelta.reset();
            syncVisibleQueue(res.error);
            return;
        }

        const auto err = delta->append(res.json);
        if (err != twoup::DeltaPages::Error::None) {
            m_activeDelta.reset();
            syncVisibleQueue(tr("Readwise returned an incomplete list. Refresh to try again."));
            return;
        }

        if (delta->hasMore()) {
            delta->waitMessage.clear();
            syncVisibleQueue();
            if (!m_requester && delta->pagesFetched() >= 3) {
                m_queueTimer.disconnect(this);
                connect(&m_queueTimer, &QTimer::timeout, this, [this, token, delta, generation]() {
                    if (m_queueGeneration != generation || m_activeDelta != delta)
                        return;
                    fetchDeltaPage(token, delta, generation);
                });
                m_queueTimer.start(kMultiPagePaceMs);
            } else {
                fetchDeltaPage(token, delta, generation);
            }
            return;
        }

        QHash<QString, QList<QVariantMap>> lists;
        for (auto it = m_queueCache.constBegin(); it != m_queueCache.constEnd(); ++it)
            lists.insert(it.key(), it.value().items);
        twoup::applyDeltaChanges(lists, delta->changes());

        const QDateTime now = QDateTime::currentDateTimeUtc();
        for (auto it = lists.constBegin(); it != lists.constEnd(); ++it)
            m_queueCache.insert(it.key(), QueueCache{it.value(), now});

        m_activeDelta.reset();
        saveDiskCache();
        syncVisibleQueue();
    }, true);
}

void Backend::syncVisibleQueue(const QString &error) {
    const QString location = m_queueLocation;
    const auto cachedIt = m_queueCache.constFind(location);
    const bool hasCache = cachedIt != m_queueCache.constEnd();
    const bool bootstrappingHere = m_activeBootstrap && m_activeBootstrap->location() == location;

    const QList<QVariantMap> baseItems = hasCache
        ? cachedIt->items
        : (bootstrappingHere ? m_activeBootstrap->newestFirst() : QList<QVariantMap>{});

    QList<QVariantMap> ordered = baseItems;
    if (m_oldestFirst && !ordered.isEmpty()) {
        QList<QVariantMap> dated;
        QList<QVariantMap> undated;
        for (const QVariantMap &item : ordered) {
            if (item.contains(QStringLiteral("savedTime")))
                dated.append(item);
            else
                undated.append(item);
        }
        std::reverse(dated.begin(), dated.end());
        ordered = dated + undated;
    }

    m_visibleItems.clear();
    m_visibleItems.reserve(ordered.size());
    for (const QVariantMap &item : ordered)
        m_visibleItems.append(item);

    m_queueComplete = hasCache;
    m_queueError = error;

    if (!error.isEmpty()) {
        m_queueState = QStringLiteral("error");
        m_queueProgress.clear();
    } else if (m_activeDelta) {
        m_queueState = QStringLiteral("loading");
        m_queueProgress = m_activeDelta->waitMessage.isEmpty()
            ? tr("Checking for updates…")
            : m_activeDelta->waitMessage;
    } else if (bootstrappingHere) {
        m_queueState = QStringLiteral("loading");
        if (!m_activeBootstrap->waitMessage.isEmpty()) {
            m_queueProgress = m_activeBootstrap->waitMessage;
        } else {
            const int found = m_activeBootstrap->items().size();
            if (location == QLatin1String("feed")) {
                m_queueProgress = hasCache
                    ? tr("Refreshing · %Ln unseen feed items found…", "", found)
                    : tr("Loading · %Ln unseen feed items found…", "", found);
            } else {
                m_queueProgress = hasCache
                    ? tr("Refreshing · %Ln readable items found…", "", found)
                    : tr("Loading · %Ln readable items found…", "", found);
            }
        }
    } else {
        m_queueState = QStringLiteral("ready");
        m_queueProgress = location == QLatin1String("feed")
            ? tr("Unseen · last 14 days")
            : QString();
    }

    emit queueChanged();
}

void Backend::pickDoc(const QString &choice) {
    if (m_mode != QLatin1String("queue"))
        return;
    const auto cachedIt = m_queueCache.constFind(m_queueLocation);
    if (cachedIt == m_queueCache.constEnd() || cachedIt->items.isEmpty())
        return;

    twoup::QueuePick pickChoice = twoup::QueuePick::Newest;
    if (choice == QLatin1String("newest"))
        pickChoice = twoup::QueuePick::Newest;
    else if (choice == QLatin1String("oldest"))
        pickChoice = twoup::QueuePick::Oldest;
    else if (choice == QLatin1String("alternate"))
        pickChoice = twoup::QueuePick::Alternate;
    else if (choice == QLatin1String("random"))
        pickChoice = twoup::QueuePick::Random;
    else
        return;

    const QString id = m_queuePickers[m_queueLocation].pick(pickChoice, cachedIt->items);
    if (id.isEmpty())
        return;
    emit queueChanged();
    openDoc(id);
}

void Backend::openDoc(const QString &id) {
    const QString key = m_secretStore->loadToken().trimmed();
    if (key.isEmpty() || id.isEmpty())
        return;

    // Prioritize opening the requested article over background queue paging,
    // since both share Readwise's 20 req/min /api/v3/list/ bucket.
    QUrl listedUrl;
    const auto cachedIt = m_queueCache.constFind(m_queueLocation);
    const QList<QVariantMap> pool = cachedIt != m_queueCache.constEnd()
        ? cachedIt->items
        : ((m_activeBootstrap && m_activeBootstrap->location() == m_queueLocation)
               ? m_activeBootstrap->items()
               : QList<QVariantMap>{});
    for (const QVariantMap &item : pool) {
        if (item.value(QStringLiteral("id")).toString() == id) {
            if (const auto parsed = twoup::normalizeUrl(item.value(QStringLiteral("source_url")).toString()))
                listedUrl = *parsed;
            break;
        }
    }

    cancelActiveQueueWork();

    const int reqToken = ++m_requestToken;
    m_pendingExtractUrl.clear();
    m_pendingExtractRequestId = 0;
    m_pendingExtractDocId.clear();
    m_pendingExtractDocLocation.clear();
    emit extractionChanged();

    m_currentDocId.clear();
    m_currentDocLocation.clear();
    m_urlError.clear();
    m_lastFailedUrl.clear();
    emit urlErrorChanged();

    m_mode = QStringLiteral("loading");
    m_loadingMessage = listedUrl.isValid()
        ? tr("Loading %1…").arg(hostLabel(listedUrl))
        : tr("Loading article…");
    emit modeChanged();
    emit loadingChanged();

    const auto url = twoup::readwiseEndpointUrl(
        QStringLiteral("/api/v3/list/"),
        {{QStringLiteral("id"), id}, {QStringLiteral("withHtmlContent"), QStringLiteral("true")}});
    if (!url) {
        showQueueView({}, tr("Invalid Readwise document request."));
        return;
    }

    performRequest(*url, QStringLiteral("GET"), {}, key, [this, id, reqToken, listedUrl](const HttpResponse &res) {
        if (m_requestToken != reqToken)
            return;

        if (!res.error.isEmpty()) {
            if (res.retryAfterSeconds > 0) {
                m_loadingMessage = tr("Readwise is busy. Retrying in %1 seconds…").arg(res.retryAfterSeconds);
                emit loadingChanged();
                QTimer::singleShot(res.retryAfterSeconds * 1000, this, [this, id, reqToken]() {
                    if (m_requestToken != reqToken)
                        return;
                    openDoc(id);
                });
                return;
            }
            showQueueView({}, res.error);
            return;
        }

        const QJsonArray results = res.json.value(QStringLiteral("results")).toArray();
        if (results.isEmpty() || !results.first().isObject()) {
            showQueueView({}, tr("That document is no longer in Reader."));
            return;
        }

        const QJsonObject doc = results.first().toObject();
        QString docLocation = doc.value(QStringLiteral("location")).toString();
        if (docLocation.isEmpty())
            docLocation = m_queueLocation;

        QUrl sourceUrl = listedUrl;
        if (const auto parsed = twoup::normalizeUrl(doc.value(QStringLiteral("source_url")).toString()))
            sourceUrl = *parsed;

        const QString html = doc.value(QStringLiteral("html_content")).toString();
        if (html.isEmpty()) {
            if (sourceUrl.isValid()) {
                startWebExtraction(sourceUrl, id, docLocation);
            } else {
                showQueueView({}, tr("Reader has no text for that document."));
            }
            return;
        }

        showArticle(
            doc.value(QStringLiteral("title")).toString(),
            doc.value(QStringLiteral("author")).toString(),
            doc.value(QStringLiteral("site_name")).toString(),
            sourceUrl.isValid() ? sourceUrl : twoup::readwiseReaderBaseUrl(),
            doc.value(QStringLiteral("dir")).toString(),
            doc.value(QStringLiteral("language")).toString(),
            html,
            id,
            docLocation);
    });
}

void Backend::openUrl(const QString &rawUrl) {
    const auto parsed = twoup::normalizeUrl(rawUrl);
    if (!parsed) {
        showQueueView({}, tr("That doesn't look like a web address."), rawUrl.trimmed());
        return;
    }
    cancelActiveQueueWork();
    startWebExtraction(*parsed, {}, {});
}

bool Backend::pasteUrl(const QString &text) {
    const QString trimmed = text.trimmed();
    if (!trimmed.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
        && !trimmed.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        return false;
    }
    const auto parsed = twoup::normalizeUrl(trimmed);
    if (!parsed)
        return false;
    cancelActiveQueueWork();
    startWebExtraction(*parsed, {}, {});
    return true;
}

void Backend::startWebExtraction(const QUrl &url, const QString &docId, const QString &docLocation) {
    const int reqToken = ++m_requestToken;
    m_urlError.clear();
    m_lastFailedUrl.clear();
    emit urlErrorChanged();

    m_pendingExtractUrl = url.toString();
    m_pendingExtractRequestId = reqToken;
    m_pendingExtractDocId = docId;
    m_pendingExtractDocLocation = docLocation;
    emit extractionChanged();

    m_mode = QStringLiteral("loading");
    m_loadingMessage = tr("Loading %1…").arg(hostLabel(url));
    emit modeChanged();
    emit loadingChanged();
}

void Backend::finishWebExtraction(int requestId, const QString &url, const QString &title,
                                  const QString &byline, const QString &site,
                                  const QString &dir, const QString &lang,
                                  const QString &content) {
    if (m_requestToken != requestId || m_pendingExtractRequestId != requestId)
        return;

    const QString docId = m_pendingExtractDocId;
    const QString docLocation = m_pendingExtractDocLocation;
    m_pendingExtractUrl.clear();
    m_pendingExtractRequestId = 0;
    m_pendingExtractDocId.clear();
    m_pendingExtractDocLocation.clear();
    emit extractionChanged();

    if (content.trimmed().isEmpty()) {
        showQueueView({}, tr("Couldn't find an article on that page."), url);
        return;
    }

    const auto parsed = twoup::normalizeUrl(url);
    showArticle(title, byline, site, parsed ? *parsed : QUrl(url), dir, lang, content, docId, docLocation);
}

void Backend::failWebExtraction(int requestId, const QString &message) {
    if (m_requestToken != requestId || m_pendingExtractRequestId != requestId)
        return;

    const QString failedUrl = m_pendingExtractUrl;
    m_pendingExtractUrl.clear();
    m_pendingExtractRequestId = 0;
    m_pendingExtractDocId.clear();
    m_pendingExtractDocLocation.clear();
    emit extractionChanged();

    showQueueView({}, message.isEmpty() ? tr("Couldn't find an article on that page.") : message, failedUrl);
}

void Backend::showArticle(const QString &title, const QString &byline, const QString &site,
                          const QUrl &url, const QString &dir, const QString &lang,
                          const QString &content, const QString &docId, const QString &docLocation) {
    m_articleRequestId = m_requestToken;
    m_articleTitle = title;
    m_articleByline = byline;
    m_articleSite = site;
    m_articleUrl = url.toString();
    m_articleBaseUrl = url;
    m_articleDir = dir;
    m_articleLang = lang;
    m_currentDocId = docId;
    m_currentDocLocation = docLocation;

    m_currentPage = 1;
    m_totalPages = 1;
    m_actionInFlight = false;
    m_actionFeedback.clear();
    m_actionFeedbackIsError = false;

    QJsonObject payload;
    payload.insert(QStringLiteral("requestId"), m_articleRequestId);
    payload.insert(QStringLiteral("title"), m_articleTitle);
    payload.insert(QStringLiteral("byline"), m_articleByline);
    payload.insert(QStringLiteral("site"), m_articleSite);
    payload.insert(QStringLiteral("url"), m_articleUrl);
    payload.insert(QStringLiteral("dir"), m_articleDir);
    payload.insert(QStringLiteral("lang"), m_articleLang);
    payload.insert(QStringLiteral("content"), content);

    const QString tmpl = readResource(QStringLiteral(":/spread.html"));
    const QString json = twoup::escapeJsonForScript(QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_spreadHtmlDocument = tmpl;
    m_spreadHtmlDocument.replace(QStringLiteral("/*__TWOUP_ARTICLE__*/"),
                                 QStringLiteral("window.TWOUP_ARTICLE = ") + json + QLatin1Char(';'));

    m_mode = QStringLiteral("article");
    emit articleChanged();
    emit pageChanged();
    emit actionChanged();
    emit modeChanged();
}

void Backend::showQueueView(const QString &notice, const QString &urlError, const QString &failedUrl) {
    ++m_requestToken;
    if (!m_pendingExtractUrl.isEmpty()) {
        m_pendingExtractUrl.clear();
        m_pendingExtractRequestId = 0;
        m_pendingExtractDocId.clear();
        m_pendingExtractDocLocation.clear();
        emit extractionChanged();
    }

    m_currentDocId.clear();
    m_currentDocLocation.clear();
    m_actionInFlight = false;
    m_actionFeedback.clear();
    m_actionFeedbackIsError = false;
    emit actionChanged();
    emit articleChanged();

    m_queueNotice = notice;
    m_urlError = urlError;
    m_lastFailedUrl = failedUrl;
    emit urlErrorChanged();

    m_mode = QStringLiteral("queue");
    emit modeChanged();
    serveQueue(false);
}

void Backend::backToQueue() {
    if (m_mode != QLatin1String("queue"))
        showQueueView();
}

void Backend::openOriginalInBrowser() {
    const QUrl url(m_articleUrl);
    if (twoup::isAllowedExternalUrl(url))
        QDesktopServices::openUrl(url);
}

void Backend::archiveCurrent(bool markRead) {
    updateCurrentDoc(twoup::DocAction::Archive, markRead);
}

void Backend::saveCurrentToLater() {
    if (m_currentDocLocation != QLatin1String("feed"))
        return;
    updateCurrentDoc(twoup::DocAction::SaveToLater, false);
}

void Backend::updateCurrentDoc(twoup::DocAction action, bool markRead) {
    const QString id = m_currentDocId;
    if (id.isEmpty() || m_updatingDocIds.contains(id))
        return;

    const QString key = m_secretStore->loadToken().trimmed();
    if (key.isEmpty()) {
        m_actionFeedback = tr("Connect Readwise Reader from the queue, then try again.");
        m_actionFeedbackIsError = true;
        emit actionChanged();
        return;
    }

    const auto url = twoup::readwiseUpdateUrl(id);
    if (!url) {
        m_actionFeedback = tr("Invalid Readwise document ID.");
        m_actionFeedbackIsError = true;
        emit actionChanged();
        return;
    }

    const QString docLocation = m_currentDocLocation;
    m_updatingDocIds.insert(id);
    m_actionInFlight = true;
    m_actionFeedback = action == twoup::DocAction::SaveToLater
        ? tr("Saving to Later…")
        : tr("Saving to Readwise…");
    m_actionFeedbackIsError = false;
    emit actionChanged();

    const QJsonObject body = twoup::readwiseUpdateBody(action, docLocation, markRead);
    performRequest(*url, QStringLiteral("PATCH"), body, key, [this, id, action, docLocation, markRead](const HttpResponse &res) {
        m_updatingDocIds.remove(id);
        if (!res.error.isEmpty()) {
            if (m_currentDocId == id) {
                m_actionInFlight = false;
                m_actionFeedbackIsError = true;
                if (action == twoup::DocAction::SaveToLater) {
                    m_actionFeedback = tr("Couldn't save to Later. %1").arg(res.error);
                } else if (markRead) {
                    m_actionFeedback = tr("Couldn't mark as read. %1").arg(res.error);
                } else if (docLocation == QLatin1String("feed")) {
                    m_actionFeedback = tr("Couldn't mark as seen. %1").arg(res.error);
                } else {
                    m_actionFeedback = tr("Couldn't archive. %1").arg(res.error);
                }
                emit actionChanged();
            }
            return;
        }

        if (m_activeBootstrap)
            m_activeBootstrap->excludeArchived(id);

        QVariantMap movedItem;
        for (auto it = m_queueCache.begin(); it != m_queueCache.end(); ++it) {
            auto &items = it.value().items;
            for (const QVariantMap &item : items) {
                if (item.value(QStringLiteral("id")).toString() == id) {
                    movedItem = item;
                    break;
                }
            }
            items.erase(std::remove_if(items.begin(), items.end(),
                                       [&](const QVariantMap &item) {
                                           return item.value(QStringLiteral("id")).toString() == id;
                                       }),
                        items.end());
        }
        if (action == twoup::DocAction::SaveToLater && m_queueCache.contains(QStringLiteral("later"))
            && !movedItem.isEmpty()) {
            auto &laterItems = m_queueCache[QStringLiteral("later")].items;
            laterItems.append(movedItem);
            laterItems = twoup::sortNewestFirst(std::move(laterItems));
        }
        saveDiskCache();

        if (m_currentDocId == id) {
            QString notice;
            if (action == twoup::DocAction::SaveToLater)
                notice = tr("Saved to Later.");
            else if (markRead)
                notice = tr("Marked as read.");
            else if (docLocation == QLatin1String("feed"))
                notice = tr("Marked as seen.");
            else
                notice = tr("Archived.");
            showQueueView(notice);
        } else if (m_mode == QLatin1String("queue")) {
            syncVisibleQueue();
        }
    });
}

void Backend::cycleReadingTheme() {
    if (m_readingTheme == QLatin1String("omarchy"))
        m_readingTheme = QStringLiteral("paper");
    else if (m_readingTheme == QLatin1String("paper"))
        m_readingTheme = QStringLiteral("sepia");
    else if (m_readingTheme == QLatin1String("sepia"))
        m_readingTheme = QStringLiteral("dark");
    else
        m_readingTheme = QStringLiteral("omarchy");
    savePrefs();
    emit prefsChanged();
}

void Backend::toggleReadingFont() {
    m_readingFont = m_readingFont == QLatin1String("serif")
        ? QStringLiteral("sans")
        : QStringLiteral("serif");
    savePrefs();
    emit prefsChanged();
}

void Backend::adjustFontSize(int delta) {
    if (delta == 0)
        m_fontSize = kDefaultFontSize;
    else
        m_fontSize = std::clamp(m_fontSize + delta, kMinFontSize, kMaxFontSize);
    savePrefs();
    emit prefsChanged();
}

void Backend::updatePageState(int page, int total) {
    const int safeTotal = std::max(1, total);
    const int safePage = std::clamp(page, 1, safeTotal);
    if (m_currentPage == safePage && m_totalPages == safeTotal)
        return;
    m_currentPage = safePage;
    m_totalPages = safeTotal;
    emit pageChanged();
}

void Backend::reportArticleFailed(int requestId) {
    if (m_articleRequestId != requestId || m_mode != QLatin1String("article"))
        return;
    showQueueView({}, tr("TwoUp couldn't display this article."), m_articleUrl);
}

void Backend::requestSpreadGo(int delta) {
    emit spreadGoRequested(delta);
}

void Backend::requestSpreadGoto(int target) {
    emit spreadGotoRequested(target);
}

void Backend::emitSpreadCommand(const QString &cmd) {
    emit spreadCommandRequested(cmd);
}

bool Backend::isAllowedExternal(const QUrl &url) const {
    return twoup::isAllowedExternalUrl(url);
}

QString Backend::styledSpreadHtml(const QVariantMap &style) const {
    if (m_spreadHtmlDocument.isEmpty())
        return {};

    const QString bg = sanitizeCssColor(style.value(QStringLiteral("bg")).toString());
    const QString fg = sanitizeCssColor(style.value(QStringLiteral("fg")).toString());
    const QString muted = sanitizeCssColor(style.value(QStringLiteral("muted")).toString());
    const QString rule = sanitizeCssColor(style.value(QStringLiteral("rule")).toString());
    const QString link = sanitizeCssColor(style.value(QStringLiteral("link")).toString());
    const bool isDark = style.value(QStringLiteral("isDark")).toBool();
    const QString fontRaw = style.value(QStringLiteral("font"), m_readingFont).toString();
    const QString font = fontRaw == QLatin1String("sans") ? QStringLiteral("sans") : QStringLiteral("serif");
    const int fontSize = std::clamp(style.value(QStringLiteral("fontSize"), m_fontSize).toInt(),
                                    kMinFontSize, kMaxFontSize);

    QString css = QStringLiteral(":root { color-scheme: ")
        + (isDark ? QStringLiteral("dark") : QStringLiteral("light")) + QLatin1Char(';');
    if (!bg.isEmpty())
        css += QStringLiteral(" --bg: ") + bg + QLatin1Char(';');
    if (!fg.isEmpty())
        css += QStringLiteral(" --fg: ") + fg + QLatin1Char(';');
    if (!muted.isEmpty())
        css += QStringLiteral(" --muted: ") + muted + QLatin1Char(';');
    if (!rule.isEmpty())
        css += QStringLiteral(" --rule: ") + rule + QLatin1Char(';');
    if (!link.isEmpty())
        css += QStringLiteral(" --link: ") + link + QLatin1Char(';');
    css += QStringLiteral(" --fs: ") + QString::number(fontSize) + QStringLiteral("px;");
    if (font == QLatin1String("sans"))
        css += QStringLiteral(" --font: system-ui, \"Inter\", \"Cantarell\", \"DejaVu Sans\", sans-serif;");
    css += QStringLiteral(" }");

    QJsonObject styleObj;
    if (!bg.isEmpty())
        styleObj.insert(QStringLiteral("bg"), bg);
    if (!fg.isEmpty())
        styleObj.insert(QStringLiteral("fg"), fg);
    if (!muted.isEmpty())
        styleObj.insert(QStringLiteral("muted"), muted);
    if (!rule.isEmpty())
        styleObj.insert(QStringLiteral("rule"), rule);
    if (!link.isEmpty())
        styleObj.insert(QStringLiteral("link"), link);
    styleObj.insert(QStringLiteral("isDark"), isDark);
    styleObj.insert(QStringLiteral("font"), font);
    styleObj.insert(QStringLiteral("fontSize"), fontSize);

    const QString styleJson = twoup::escapeJsonForScript(QJsonDocument(styleObj).toJson(QJsonDocument::Compact));

    QString out = m_spreadHtmlDocument;
    out.replace(QStringLiteral("/*__TWOUP_STYLE__*/"), css);
    out.replace(QStringLiteral("/*__TWOUP_INITIAL_STYLE__*/"),
                QStringLiteral("window.TWOUP_STYLE = ") + styleJson + QLatin1Char(';'));
    return out;
}

void Backend::attachWindow(QWindow *window) {
    if (m_window == window)
        return;
    if (m_window) {
        m_window->removeEventFilter(this);
        disconnect(m_window, nullptr, this, nullptr);
    }

    m_window = window;
    m_windowExposed = true;
    m_wasEverExposed = window && window->isExposed();
    m_sceneGraphStopped = false;
    if (!window)
        return;

    window->installEventFilter(this);

    auto markSceneGraphStopped = [this]() {
        m_sceneGraphStopped = true;
        if (!m_window || !m_wasEverExposed)
            return;
        if (!m_window->isExposed()) {
            if (m_windowExposed) {
                m_windowExposed = false;
                emit windowExposedChanged();
            }
        } else if (m_mode == QLatin1String("article")) {
            m_sceneGraphStopped = false;
            emit spreadRefreshRequested(true);
        }
    };

    if (auto *quickWindow = qobject_cast<QQuickWindow *>(window)) {
        // Qt Quick emits these from the render thread when a Wayland window is
        // hidden/suspended on an inactive workspace and WebEngine releases its
        // composited texture. Queue back to the GUI thread so we trigger a fresh
        // Chromium frame when the window returns.
        connect(quickWindow, &QQuickWindow::sceneGraphAboutToStop, this, markSceneGraphStopped, Qt::QueuedConnection);
        connect(quickWindow, &QQuickWindow::sceneGraphInvalidated, this, markSceneGraphStopped, Qt::QueuedConnection);
    }

    connect(window, &QWindow::activeChanged, this, [this]() {
        if (!m_window || !m_window->isActive() || !m_window->isExposed())
            return;
        if (!m_windowExposed || m_sceneGraphStopped) {
            const bool alreadyVisible = m_windowExposed;
            m_sceneGraphStopped = false;
            if (!m_windowExposed) {
                m_windowExposed = true;
                emit windowExposedChanged();
            }
            emit spreadRefreshRequested(alreadyVisible);
        }
    });
}

bool Backend::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && event->type() == QEvent::Expose) {
        const bool nowExposed = m_window->isExposed();
        if (nowExposed) {
            const bool returning = !m_windowExposed || m_sceneGraphStopped;
            const bool alreadyVisible = m_windowExposed;
            m_wasEverExposed = true;
            m_sceneGraphStopped = false;
            if (!m_windowExposed) {
                m_windowExposed = true;
                emit windowExposedChanged();
            }
            if (returning)
                emit spreadRefreshRequested(alreadyVisible);
        } else if (m_wasEverExposed && m_windowExposed) {
            m_windowExposed = false;
            emit windowExposedChanged();
        }
    }
    return QObject::eventFilter(watched, event);
}
