#include "backend.h"

#include <QDesktopServices>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>

#include <algorithm>

namespace {

constexpr int kDefaultFontSize = 20;
constexpr int kMinFontSize = 13;
constexpr int kMaxFontSize = 34;
constexpr qint64 kQueueCacheTtlSeconds = 120;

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

} // namespace

Backend::Backend(std::unique_ptr<twoup::SecretStore> secretStore,
                 const QString &settingsPath,
                 HttpRequester requester,
                 QObject *parent)
    : QObject(parent),
      m_secretStore(secretStore ? std::move(secretStore) : twoup::createLibSecretStore()),
      m_settings(settingsPath.isEmpty()
                     ? std::make_unique<QSettings>(QStringLiteral("twoup"), QStringLiteral("twoup"))
                     : std::make_unique<QSettings>(settingsPath, QSettings::IniFormat)),
      m_requester(std::move(requester)) {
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

void Backend::performRequest(const QUrl &url, const QString &method, const QJsonObject &body,
                             const QString &token, HttpCallback cb) {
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

    connect(reply, &QNetworkReply::finished, this, [reply, cb = std::move(cb)]() {
        reply->deleteLater();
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
        m_connected = true;
        m_tokenError.clear();
        m_queueCache.clear();
        m_queueLoads.clear();
        m_queuePickers.clear();
        serveQueue(true);
    });
}

void Backend::disconnectReadwise() {
    m_secretStore->clearToken();
    m_connected = false;
    m_queueCache.clear();
    m_queueLoads.clear();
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
    if (m_queueLoads.contains(location)) {
        syncVisibleQueue();
        return;
    }

    const QString key = m_secretStore->loadToken().trimmed();
    if (key.isEmpty()) {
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

    if (!force) {
        const auto it = m_queueCache.constFind(location);
        if (it != m_queueCache.constEnd()
            && it->fetchedAt.secsTo(QDateTime::currentDateTimeUtc()) < kQueueCacheTtlSeconds) {
            syncVisibleQueue();
            return;
        }
    }

    auto load = std::make_shared<twoup::QueuePages>(location);
    m_queueLoads.insert(location, load);
    syncVisibleQueue();
    fetchQueuePage(location, key, load);
}

void Backend::fetchQueuePage(const QString &location, const QString &token,
                             const std::shared_ptr<twoup::QueuePages> &load) {
    const auto queryItems = twoup::readwiseQueueQueryItems(location, load->cursor(), load->updatedAfter());
    const auto url = twoup::readwiseEndpointUrl(QStringLiteral("/api/v3/list/"), queryItems);
    if (!url) {
        m_queueLoads.remove(location);
        if (m_queueLocation == location)
            syncVisibleQueue(tr("Invalid Readwise queue request."));
        return;
    }

    performRequest(*url, QStringLiteral("GET"), {}, token, [this, location, token, load](const HttpResponse &res) {
        if (m_queueLoads.value(location) != load)
            return;

        if (!res.error.isEmpty()) {
            if (res.retryAfterSeconds > 0) {
                load->waitMessage = tr("Readwise is busy. Resuming in %1 seconds…").arg(res.retryAfterSeconds);
                if (m_queueLocation == location)
                    syncVisibleQueue();
                QTimer::singleShot(res.retryAfterSeconds * 1000, this, [this, location, token, load]() {
                    if (m_queueLoads.value(location) != load)
                        return;
                    fetchQueuePage(location, token, load);
                });
                return;
            }
            m_queueLoads.remove(location);
            if (m_queueLocation == location)
                syncVisibleQueue(res.error);
            return;
        }

        const auto err = load->append(res.json);
        if (err != twoup::QueuePages::Error::None) {
            m_queueLoads.remove(location);
            if (m_queueLocation == location)
                syncVisibleQueue(tr("Readwise returned an incomplete list. Refresh to try again."));
            return;
        }

        if (load->hasMore()) {
            load->waitMessage.clear();
            if (m_queueLocation == location)
                syncVisibleQueue();
            fetchQueuePage(location, token, load);
            return;
        }

        m_queueCache.insert(location, QueueCache{load->newestFirst(), QDateTime::currentDateTimeUtc()});
        m_queueLoads.remove(location);
        if (m_queueLocation == location)
            syncVisibleQueue();
    });
}

void Backend::syncVisibleQueue(const QString &error) {
    const QString location = m_queueLocation;
    const auto cachedIt = m_queueCache.constFind(location);
    const auto load = m_queueLoads.value(location);

    const bool hasCache = cachedIt != m_queueCache.constEnd();
    const QList<QVariantMap> baseItems = hasCache
        ? cachedIt->items
        : (load ? load->newestFirst() : QList<QVariantMap>{});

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
    } else if (load) {
        m_queueState = QStringLiteral("loading");
        if (!load->waitMessage.isEmpty()) {
            m_queueProgress = load->waitMessage;
        } else {
            const int found = load->items().size();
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
            ? tr("Unseen · last 30 days")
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

    QUrl listedUrl;
    const auto cachedIt = m_queueCache.constFind(m_queueLocation);
    const QList<QVariantMap> pool = cachedIt != m_queueCache.constEnd()
        ? cachedIt->items
        : (m_queueLoads.contains(m_queueLocation) ? m_queueLoads.value(m_queueLocation)->items() : QList<QVariantMap>{});
    for (const QVariantMap &item : pool) {
        if (item.value(QStringLiteral("id")).toString() == id) {
            if (const auto parsed = twoup::normalizeUrl(item.value(QStringLiteral("source_url")).toString()))
                listedUrl = *parsed;
            break;
        }
    }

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

        for (auto it = m_queueLoads.begin(); it != m_queueLoads.end(); ++it)
            it.value()->excludeArchived(id);
        for (auto it = m_queueCache.begin(); it != m_queueCache.end(); ++it) {
            auto &items = it.value().items;
            items.erase(std::remove_if(items.begin(), items.end(),
                                       [&](const QVariantMap &item) {
                                           return item.value(QStringLiteral("id")).toString() == id;
                                       }),
                        items.end());
        }
        if (action == twoup::DocAction::SaveToLater) {
            m_queueCache.remove(QStringLiteral("later"));
            m_queueLoads.remove(QStringLiteral("later"));
        }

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
