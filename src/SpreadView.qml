import QtQuick
import QtWebEngine

Item {
    id: root

    readonly property var bookPalette: {
        if (backend.readingTheme === "paper") {
            return {
                bg: "#fbf9f4", fg: "#1f1d1a", muted: "#6c665c",
                rule: "#e4dfd4", link: "#8a4512", isDark: false
            }
        }
        if (backend.readingTheme === "sepia") {
            return {
                bg: "#f3ead6", fg: "#3a2e1f", muted: "#6b5d46",
                rule: "#dccfb2", link: "#8a4b14", isDark: false
            }
        }
        if (backend.readingTheme === "dark") {
            return {
                bg: "#161616", fg: "#d9d4ca", muted: "#96918a",
                rule: "#2e2e2e", link: "#e0a96d", isDark: true
            }
        }
        return {
            bg: theme.background,
            fg: theme.foreground,
            muted: theme.colors.color8 || Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.65),
            rule: theme.colors.selection || Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.18),
            link: theme.accent,
            isDark: !theme.light
        }
    }

    readonly property var extractView: viewsLoader.item ? viewsLoader.item.extractView : null
    readonly property var readerView: viewsLoader.item ? viewsLoader.item.readerView : null
    property int loadedArticleRequestId: 0
    property bool forceHideForReset: false

    function cssColor(c) {
        if (typeof c === "string")
            return c
        if (!c || typeof c.r !== "number")
            return String(c || "")
        const r = Math.round(c.r * 255)
        const g = Math.round(c.g * 255)
        const b = Math.round(c.b * 255)
        if (c.a === undefined || c.a >= 0.999) {
            return "#"
                + r.toString(16).padStart(2, "0")
                + g.toString(16).padStart(2, "0")
                + b.toString(16).padStart(2, "0")
        }
        return "rgba(" + r + ", " + g + ", " + b + ", " + Number(c.a.toFixed(3)) + ")"
    }

    function currentStyleConfig() {
        return {
            bg: cssColor(root.bookPalette.bg),
            fg: cssColor(root.bookPalette.fg),
            muted: cssColor(root.bookPalette.muted),
            rule: cssColor(root.bookPalette.rule),
            link: cssColor(root.bookPalette.link),
            isDark: Boolean(root.bookPalette.isDark),
            font: backend.readingFont,
            fontSize: backend.fontSize
        }
    }

    function go(delta) {
        if (!readerView)
            return
        readerView.runJavaScript("window.twoupGo && window.twoupGo(" + delta + ");")
    }

    function gotoTarget(target) {
        if (!readerView)
            return
        readerView.runJavaScript("window.twoupGoto && window.twoupGoto(" + target + ");")
    }

    function pushStyle() {
        if (!readerView)
            return
        readerView.runJavaScript("window.twoupApplyStyle && window.twoupApplyStyle(" + JSON.stringify(currentStyleConfig()) + ");")
    }

    function refreshView(needsVisibilityCycle) {
        if (!readerView || backend.mode !== "article")
            return
        // If WebEngine stayed visible across a scene-graph stop, cycle
        // visibility so RenderWidgetHostViewQt receives notifyHidden/Shown.
        if (needsVisibilityCycle && readerView.visible) {
            forceHideForReset = true
            forceHideForReset = false
        }
        readerView.update()
        readerView.runJavaScript("window.twoupRepaint && window.twoupRepaint();")
        if (Window.active && !Window.activeFocusItem)
            readerView.forceActiveFocus()
    }

    function loadCurrentArticle() {
        if (!readerView || backend.mode !== "article" || !backend.spreadHtmlDocument)
            return
        if (loadedArticleRequestId === backend.articleRequestId)
            return
        loadedArticleRequestId = backend.articleRequestId
        readerView.loadHtml(backend.styledSpreadHtml(currentStyleConfig()), backend.articleBaseUrl)
    }

    property int activeExtractId: 0
    property bool extracting: false

    function startExtraction() {
        if (!extractView)
            return
        if (!backend.hasPendingExtraction) {
            extractSettleTimer.stop()
            extractTimeoutTimer.stop()
            activeExtractId = 0
            extracting = false
            if (extractView.url.toString() !== "about:blank")
                extractView.url = "about:blank"
            return
        }
        activeExtractId = backend.pendingExtractRequestId
        extracting = false
        extractSettleTimer.stop()
        extractTimeoutTimer.restart()
        extractView.url = backend.pendingExtractUrl
    }

    function runExtractionNow() {
        const reqId = activeExtractId
        if (!extractView || reqId === 0 || extracting || reqId !== backend.pendingExtractRequestId)
            return
        extracting = true
        extractSettleTimer.stop()
        extractTimeoutTimer.stop()

        const baseUrl = extractView.url.toString() || backend.pendingExtractUrl
        const script = backend.extractorScript + "\n(function(){ try { return JSON.stringify({ ok: true, article: __twoupExtract(null, " + JSON.stringify(baseUrl) + ") }); } catch (e) { return JSON.stringify({ ok: false, error: String(e) }); } })();"
        extractView.runJavaScript(script, function(raw) {
            if (reqId !== backend.pendingExtractRequestId)
                return
            if (extractView)
                extractView.url = "about:blank"
            if (!raw || typeof raw !== "string") {
                backend.failWebExtraction(reqId, qsTr("Couldn't read that page."))
                return
            }
            try {
                const parsed = JSON.parse(raw)
                if (!parsed.ok) {
                    backend.failWebExtraction(reqId, qsTr("Couldn't read that page (%1).").arg(parsed.error || ""))
                    return
                }
                const a = parsed.article
                if (!a || !a.content) {
                    backend.failWebExtraction(reqId, qsTr("Couldn't find an article on that page."))
                    return
                }
                backend.finishWebExtraction(
                    reqId, baseUrl,
                    a.title || "", a.byline || "", a.site || "",
                    a.dir || "", a.lang || "", a.content || ""
                )
            } catch (err) {
                backend.failWebExtraction(reqId, qsTr("Couldn't read that page."))
            }
        })
    }

    Timer {
        id: extractSettleTimer
        interval: 800
        repeat: false
        onTriggered: root.runExtractionNow()
    }

    Timer {
        id: extractTimeoutTimer
        interval: 20000
        repeat: false
        onTriggered: root.runExtractionNow()
    }

    // WebEngineProfilePrototype only constructs its instance() in
    // componentComplete(), which runs after sibling QML bindings evaluate.
    // Delay creating the WebEngineViews via viewsLoader until root finishes
    // completing so both prototype instances are guaranteed non-null.
    WebEngineProfilePrototype {
        id: readerProfileProto
    }

    WebEngineProfilePrototype {
        id: loaderProfileProto
    }

    property bool profilesReady: false

    Loader {
        id: viewsLoader
        anchors.fill: parent
        active: root.profilesReady
        sourceComponent: Component {
            Item {
                property alias extractView: extractViewItem
                property alias readerView: readerViewItem

                // Hidden loader view for extracting arbitrary web URLs with Readability.
                WebEngineView {
                    id: extractViewItem
                    width: 1024
                    height: 768
                    visible: false
                    profile: loaderProfileProto.instance()
                    settings.javascriptEnabled: true
                    settings.javascriptCanOpenWindows: false
                    settings.playbackRequiresUserGesture: true

                    onLoadingChanged: function(loadRequest) {
                        if (root.activeExtractId === 0 || root.activeExtractId !== backend.pendingExtractRequestId)
                            return
                        if (loadRequest.status === WebEngineView.LoadSucceededStatus) {
                            extractSettleTimer.restart()
                        } else if (loadRequest.status === WebEngineView.LoadFailedStatus) {
                            if (loadRequest.errorDomain === WebEngineView.InternalErrorDomain)
                                return
                            root.runExtractionNow()
                        }
                    }
                }

                // Visible two-page book spread renderer.
                WebEngineView {
                    id: readerViewItem
                    anchors.fill: parent
                    visible: backend.mode === "article" && backend.windowExposed && !root.forceHideForReset
                    backgroundColor: root.bookPalette.bg
                    profile: readerProfileProto.instance()
                    settings.javascriptEnabled: true
                    settings.javascriptCanOpenWindows: false
                    settings.pluginsEnabled: false
                    settings.playbackRequiresUserGesture: true

                    onLoadingChanged: function(loadRequest) {
                        if (loadRequest.status === WebEngineView.LoadSucceededStatus)
                            root.pushStyle()
                    }

                    onNavigationRequested: function(request) {
                        if (request.navigationType === WebEngineNavigationRequest.LinkClickedNavigation) {
                            request.reject()
                            if (backend.isAllowedExternal(request.url))
                                Qt.openUrlExternally(request.url)
                            return
                        }
                        if (request.navigationType === WebEngineNavigationRequest.OtherNavigation
                            || request.navigationType === WebEngineNavigationRequest.TypedNavigation) {
                            request.accept()
                            return
                        }
                        request.reject()
                    }

                    onTitleChanged: {
                        const t = readerViewItem.title || ""
                        if (!t.startsWith("twoup:"))
                            return
                        const first = t.indexOf(":", 6)
                        if (first < 0)
                            return
                        try {
                            const msg = JSON.parse(t.slice(first + 1))
                            if (msg.type === "page") {
                                backend.updatePageState(msg.page, msg.pages)
                            } else if (msg.type === "failed") {
                                backend.reportArticleFailed(msg.requestId)
                            } else if (msg.type === "cmd") {
                                backend.emitSpreadCommand(msg.cmd)
                            }
                        } catch (e) {}
                    }
                }
            }
        }
    }

    Connections {
        target: backend
        function onArticleChanged() { root.loadCurrentArticle() }
        function onModeChanged() {
            if (backend.mode === "article")
                root.loadCurrentArticle()
            else
                root.loadedArticleRequestId = 0
        }
        function onPrefsChanged() { root.pushStyle() }
        function onExtractionChanged() { root.startExtraction() }
        function onSpreadRefreshRequested(needsVisibilityCycle) { root.refreshView(needsVisibilityCycle) }
        function onSpreadGoRequested(delta) { root.go(delta) }
        function onSpreadGotoRequested(target) { root.gotoTarget(target) }
    }

    Connections {
        target: theme
        function onChanged() { root.pushStyle() }
    }

    Component.onCompleted: {
        profilesReady = true
        loadCurrentArticle()
        startExtraction()
    }
}
