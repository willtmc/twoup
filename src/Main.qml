import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1080
    height: 760
    minimumWidth: 640
    minimumHeight: 480
    visible: true
    title: backend.mode === "article" && backend.articleTitle ? backend.articleTitle : "TwoUp"
    color: backend.mode === "article" ? win.readingPalette.bg : theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    Component.onCompleted: backend.attachWindow(win)

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool typing: urlField.activeFocus || tokenField.activeFocus || help.opened
    property bool disconnectArmed: false

    // Active reading palette: follows the live Omarchy theme when set to
    // "omarchy", or switches to classic Paper, Sepia, or Dark book surfaces.
    readonly property var readingPalette: {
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

    function readingThemeLabel(name) {
        if (name === "paper") return qsTr("Paper")
        if (name === "sepia") return qsTr("Sepia")
        if (name === "dark") return qsTr("Dark")
        return qsTr("Omarchy")
    }

    function toggleFullscreen() {
        win.visibility = win.visibility === Window.FullScreen ? Window.Windowed : Window.FullScreen
    }

    function formatItemMeta(item) {
        let parts = []
        let site = item.site_name || ""
        if (!site && item.source_url) {
            try {
                const m = String(item.source_url).match(/^https?:\/\/(?:www\.)?([^\/]+)/i)
                if (m) site = m[1]
            } catch (e) {}
        }
        if (site) parts.push(site)
        if (item.author) parts.push(item.author)
        if (item.word_count && item.word_count > 0) {
            const mins = Math.max(1, Math.round(item.word_count / 230))
            parts.push(qsTr("%1 min").arg(mins.toLocaleString(Qt.locale(), 'f', 0)))
        }
        if (item.reading_progress && item.reading_progress > 0.02) {
            const pct = Math.round(item.reading_progress * 100)
            parts.push(qsTr("%1% read").arg(pct.toLocaleString(Qt.locale(), 'f', 0)))
        }
        return parts.join(" · ")
    }

    function formatSavedDate(savedTime) {
        // Read translator.language so Qt re-evaluates on live language switch.
        const _lang = translator.language
        if (!_lang || typeof savedTime !== "number" || !isFinite(savedTime))
            return ""
        const d = new Date(savedTime * 1000)
        return Qt.locale().toString(d, Locale.ShortFormat).split(" ")[0]
    }

    function handleSpreadCommand(cmd) {
        if (cmd === "back") backend.backToQueue()
        else if (cmd === "zoomIn") backend.adjustFontSize(1)
        else if (cmd === "zoomOut") backend.adjustFontSize(-1)
        else if (cmd === "zoomReset") backend.adjustFontSize(0)
        else if (cmd === "theme") backend.cycleReadingTheme()
        else if (cmd === "font") backend.toggleReadingFont()
        else if (cmd === "original") backend.openOriginalInBrowser()
        else if (cmd === "archive") backend.archiveCurrent(backend.isLastSpread)
        else if (cmd === "saveLater") backend.saveCurrentToLater()
        else if (cmd === "help") help.opened ? help.close() : help.open()
        else if (cmd === "fullscreen") toggleFullscreen()
        else if (cmd === "quit") Qt.quit()
    }

    Timer {
        id: disconnectResetTimer
        interval: 4000
        repeat: false
        onTriggered: win.disconnectArmed = false
    }

    // Global shortcuts
    Shortcut { sequence: "?"; enabled: !urlField.activeFocus && !tokenField.activeFocus; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "F11"; onActivated: win.toggleFullscreen() }
    Shortcut { sequence: "Ctrl+Shift+F"; onActivated: win.toggleFullscreen() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Q"; enabled: !win.typing && backend.mode === "queue"; onActivated: Qt.quit() }
    Shortcut { sequence: "Ctrl+L"; enabled: !help.opened; onActivated: { backend.backToQueue(); urlField.forceActiveFocus(); urlField.selectAll() } }
    Shortcut { sequence: "Ctrl+["; enabled: backend.mode !== "queue" && !help.opened; onActivated: backend.backToQueue() }
    Shortcut {
        sequence: "Escape"
        onActivated: {
            if (help.opened) {
                help.close()
            } else if (urlField.activeFocus) {
                urlField.focus = false
            } else if (tokenField.activeFocus) {
                tokenField.focus = false
            } else if (backend.mode !== "queue") {
                backend.backToQueue()
            } else if (win.visibility === Window.FullScreen) {
                win.visibility = Window.Windowed
            }
        }
    }
    Shortcut { sequence: "T"; enabled: !win.typing; onActivated: backend.cycleReadingTheme() }

    // Queue shortcuts
    Shortcut { sequence: "N"; enabled: !win.typing && backend.mode === "queue" && backend.queueComplete && backend.queueItemCount > 0; onActivated: backend.pickDoc("newest") }
    Shortcut { sequence: "O"; enabled: !win.typing && backend.mode === "queue" && backend.queueComplete && backend.queueItemCount > 0; onActivated: backend.pickDoc("oldest") }
    Shortcut { sequence: "X"; enabled: !win.typing && backend.mode === "queue" && backend.queueComplete && backend.queueItemCount > 0; onActivated: backend.pickDoc("alternate") }
    Shortcut { sequence: "S"; enabled: !win.typing && backend.mode === "queue" && backend.queueComplete && backend.queueItemCount > 0; onActivated: backend.pickDoc("random") }
    Shortcut { sequence: "R"; enabled: !win.typing && backend.mode === "queue" && backend.connected; onActivated: backend.refreshQueue() }
    Shortcut { sequence: "Down"; enabled: !win.typing && backend.mode === "queue" && queueList.count > 0; onActivated: queueList.incrementCurrentIndex() }
    Shortcut { sequence: "J"; enabled: !win.typing && backend.mode === "queue" && queueList.count > 0; onActivated: queueList.incrementCurrentIndex() }
    Shortcut { sequence: "Up"; enabled: !win.typing && backend.mode === "queue" && queueList.count > 0; onActivated: queueList.decrementCurrentIndex() }
    Shortcut { sequence: "K"; enabled: !win.typing && backend.mode === "queue" && queueList.count > 0; onActivated: queueList.decrementCurrentIndex() }
    Shortcut {
        sequence: "Return"
        enabled: !win.typing && backend.mode === "queue" && queueList.count > 0 && queueList.currentIndex >= 0
        onActivated: {
            const doc = backend.queueItems[queueList.currentIndex]
            if (doc && doc.id) backend.openDoc(doc.id)
        }
    }

    // Article shortcuts (when QML holds focus)
    Shortcut { sequence: "Right"; enabled: !win.typing && backend.mode === "article"; onActivated: backend.requestSpreadGo(1) }
    Shortcut { sequence: "Space"; enabled: !win.typing && backend.mode === "article"; onActivated: backend.requestSpreadGo(1) }
    Shortcut { sequence: "Left"; enabled: !win.typing && backend.mode === "article"; onActivated: backend.requestSpreadGo(-1) }
    Shortcut { sequence: "Shift+Space"; enabled: !win.typing && backend.mode === "article"; onActivated: backend.requestSpreadGo(-1) }
    Shortcut { sequence: "Home"; enabled: !win.typing && backend.mode === "article"; onActivated: backend.requestSpreadGoto(0) }
    Shortcut { sequence: "End"; enabled: !win.typing && backend.mode === "article"; onActivated: backend.requestSpreadGoto(-1) }
    Shortcut { sequence: "F"; enabled: !win.typing && backend.mode === "article"; onActivated: backend.toggleReadingFont() }
    Shortcut { sequence: "O"; enabled: !win.typing && backend.mode === "article"; onActivated: backend.openOriginalInBrowser() }
    Shortcut { sequence: "A"; enabled: !win.typing && backend.mode === "article" && backend.currentDocId !== ""; onActivated: backend.archiveCurrent(backend.isLastSpread) }
    Shortcut { sequence: "S"; enabled: !win.typing && backend.mode === "article" && backend.currentDocLocation === "feed"; onActivated: backend.saveCurrentToLater() }
    Shortcut { sequence: "+"; enabled: !win.typing && backend.mode === "article"; onActivated: backend.adjustFontSize(1) }
    Shortcut { sequence: "="; enabled: !win.typing && backend.mode === "article"; onActivated: backend.adjustFontSize(1) }
    Shortcut { sequence: "-"; enabled: !win.typing && backend.mode === "article"; onActivated: backend.adjustFontSize(-1) }
    Shortcut { sequence: "0"; enabled: !win.typing && backend.mode === "article"; onActivated: backend.adjustFontSize(0) }
    Shortcut { sequence: "Ctrl++"; enabled: backend.mode === "article"; onActivated: backend.adjustFontSize(1) }
    Shortcut { sequence: "Ctrl+="; enabled: backend.mode === "article"; onActivated: backend.adjustFontSize(1) }
    Shortcut { sequence: "Ctrl+-"; enabled: backend.mode === "article"; onActivated: backend.adjustFontSize(-1) }
    Shortcut { sequence: "Ctrl+0"; enabled: backend.mode === "article"; onActivated: backend.adjustFontSize(0) }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        StackLayout {
            id: stack
            anchors.fill: parent
            currentIndex: backend.mode === "loading" ? 1 : (backend.mode === "article" ? 2 : 0)

            // Mode 0: Start & Readwise Reader Queue
            Item {
                id: queuePage

                ColumnLayout {
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: Math.min(780, parent.width - 48)
                    anchors.topMargin: 28
                    anchors.bottomMargin: 20
                    spacing: 14

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        Label {
                            text: "TwoUp"
                            font.family: "serif"
                            font.pixelSize: 34
                            color: theme.foreground
                        }

                        Item { Layout.fillWidth: true }

                        Button {
                            id: themeButton
                            objectName: "themeButton"
                            flat: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            text: qsTr("Theme: %1").arg(win.readingThemeLabel(backend.readingTheme))
                            onClicked: backend.cycleReadingTheme()
                        }

                        Button {
                            id: helpButton
                            objectName: "helpButton"
                            flat: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            text: qsTr("Shortcuts")
                            onClicked: help.open()
                        }
                    }

                    Label {
                        visible: backend.urlError !== "" || backend.queueNotice !== ""
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: backend.urlError !== "" ? backend.urlError : backend.queueNotice
                        color: backend.urlError !== "" ? (theme.colors.red || "#e05252") : theme.accent
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10

                        TextField {
                            id: urlField
                            objectName: "urlField"
                            Layout.fillWidth: true
                            placeholderText: qsTr("Paste an article URL")
                            text: backend.lastFailedUrl
                            onAccepted: {
                                if (text.trim() !== "")
                                    backend.openUrl(text)
                            }
                        }

                        Button {
                            id: readButton
                            objectName: "readButton"
                            text: qsTr("Read")
                            highlighted: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            onClicked: {
                                if (urlField.text.trim() !== "")
                                    backend.openUrl(urlField.text)
                            }
                            contentItem: Label {
                                text: readButton.text
                                font: readButton.font
                                color: theme.accentForeground
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: theme.colors.selection || Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.16)
                    }

                    // Disconnected: Readwise token setup
                    ColumnLayout {
                        visible: !backend.connected
                        Layout.fillWidth: true
                        Layout.topMargin: 8
                        spacing: 12

                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: qsTr("Connect Readwise Reader to read your Inbox, Later, Shortlist, and Feed here.")
                            color: theme.foreground
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            TextField {
                                id: tokenField
                                objectName: "tokenField"
                                Layout.fillWidth: true
                                echoMode: TextInput.Password
                                placeholderText: qsTr("Readwise access token")
                                onAccepted: {
                                    if (text.trim() !== "") {
                                        backend.connectReadwise(text)
                                        text = ""
                                    }
                                }
                            }

                            Button {
                                id: connectButton
                                objectName: "connectButton"
                                text: qsTr("Connect")
                                highlighted: true
                                focusPolicy: Qt.NoFocus
                                Material.roundedScale: theme.radius
                                onClicked: {
                                    if (tokenField.text.trim() !== "") {
                                        backend.connectReadwise(tokenField.text)
                                        tokenField.text = ""
                                    }
                                }
                                contentItem: Label {
                                    text: connectButton.text
                                    font: connectButton.font
                                    color: theme.accentForeground
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: qsTr("Get a token at readwise.io/access_token. TwoUp stores it in your desktop keyring.")
                            color: theme.colors.color8 || Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.7)
                            font.pixelSize: 13
                        }

                        Label {
                            objectName: "tokenError"
                            visible: backend.tokenError !== ""
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: backend.tokenError
                            color: theme.colors.red || "#e05252"
                        }

                        Item { Layout.fillHeight: true }
                    }

                    // Connected: Readwise Reader queue + Feed
                    ColumnLayout {
                        visible: backend.connected
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        spacing: 10

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            Repeater {
                                model: [
                                    { key: "new", label: qsTr("Inbox") },
                                    { key: "later", label: qsTr("Later") },
                                    { key: "shortlist", label: qsTr("Shortlist") },
                                    { key: "feed", label: qsTr("Feed") }
                                ]
                                delegate: Button {
                                    id: tabBtn
                                    required property var modelData
                                    readonly property bool active: backend.queueLocation === modelData.key
                                    objectName: "tab-" + modelData.key
                                    flat: true
                                    focusPolicy: Qt.NoFocus
                                    Material.roundedScale: Math.min(4, theme.radius)
                                    text: active && backend.queueComplete
                                        ? modelData.label + " " + backend.queueItemCount.toLocaleString(Qt.locale(), 'f', 0)
                                        : modelData.label
                                    font.bold: active
                                    contentItem: Label {
                                        text: tabBtn.text
                                        font: tabBtn.font
                                        color: tabBtn.active ? theme.accent : theme.foreground
                                        opacity: tabBtn.active ? 1.0 : 0.72
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    onClicked: {
                                        queueList.currentIndex = 0
                                        backend.selectLocation(modelData.key)
                                    }
                                }
                            }

                            Item { Layout.fillWidth: true }

                            Button {
                                objectName: "refreshButton"
                                flat: true
                                focusPolicy: Qt.NoFocus
                                enabled: backend.queueState !== "loading"
                                Material.roundedScale: Math.min(4, theme.radius)
                                text: qsTr("Refresh")
                                onClicked: backend.refreshQueue()
                            }

                            Button {
                                id: disconnectButton
                                objectName: "disconnectButton"
                                flat: true
                                focusPolicy: Qt.NoFocus
                                Material.roundedScale: Math.min(4, theme.radius)
                                text: win.disconnectArmed ? qsTr("Confirm disconnect?") : qsTr("Disconnect")
                                contentItem: Label {
                                    text: disconnectButton.text
                                    font: disconnectButton.font
                                    color: win.disconnectArmed ? (theme.colors.red || "#e05252") : theme.foreground
                                    opacity: win.disconnectArmed ? 1.0 : 0.72
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                                onClicked: {
                                    if (!win.disconnectArmed) {
                                        win.disconnectArmed = true
                                        disconnectResetTimer.restart()
                                    } else {
                                        win.disconnectArmed = false
                                        disconnectResetTimer.stop()
                                        backend.disconnectReadwise()
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Label {
                                text: qsTr("Read")
                                opacity: 0.72
                                font.pixelSize: 13
                            }

                            Repeater {
                                model: [
                                    { key: "newest", label: qsTr("Newest (N)") },
                                    { key: "oldest", label: qsTr("Oldest (O)") },
                                    { key: "alternate", label: qsTr("Alternate (X)") },
                                    { key: "random", label: qsTr("Random (S)") }
                                ]
                                delegate: Button {
                                    required property var modelData
                                    objectName: "pick-" + modelData.key
                                    focusPolicy: Qt.NoFocus
                                    enabled: backend.queueComplete && backend.queueItemCount > 0
                                    Material.roundedScale: Math.min(4, theme.radius)
                                    text: modelData.label
                                    onClicked: backend.pickDoc(modelData.key)
                                }
                            }

                            Item { Layout.fillWidth: true }

                            Button {
                                objectName: "sortButton"
                                flat: true
                                focusPolicy: Qt.NoFocus
                                Material.roundedScale: Math.min(4, theme.radius)
                                text: backend.oldestFirst ? qsTr("Saved ↑") : qsTr("Saved ↓")
                                onClicked: backend.toggleSortOrder()
                            }
                        }

                        Label {
                            objectName: "queueProgress"
                            visible: backend.queueProgress !== "" || backend.queueError !== ""
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: backend.queueError !== "" ? backend.queueError : backend.queueProgress
                            color: backend.queueError !== ""
                                ? (theme.colors.red || "#e05252")
                                : (theme.colors.color8 || Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.7))
                            font.pixelSize: 13
                        }

                        Item {
                            Layout.fillWidth: true
                            Layout.fillHeight: true

                            ListView {
                                id: queueList
                                objectName: "queueList"
                                anchors.fill: parent
                                clip: true
                                model: backend.queueItems
                                spacing: 2
                                currentIndex: count > 0 ? 0 : -1

                                delegate: Rectangle {
                                    required property int index
                                    required property var modelData
                                    width: ListView.view.width
                                    height: rowCol.implicitHeight + 20
                                    radius: Math.min(4, theme.radius)
                                    color: ListView.isCurrentItem
                                        ? (theme.colors.selection || Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.16))
                                        : "transparent"

                                    RowLayout {
                                        id: rowCol
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 10
                                        spacing: 14

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 3

                                            Label {
                                                Layout.fillWidth: true
                                                text: modelData.title || modelData.source_url || qsTr("Untitled")
                                                font.family: "serif"
                                                font.pixelSize: 17
                                                wrapMode: Text.Wrap
                                                maximumLineCount: 2
                                                elide: Text.ElideRight
                                                color: theme.foreground
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                visible: text !== ""
                                                text: win.formatItemMeta(modelData)
                                                font.pixelSize: 12
                                                elide: Text.ElideRight
                                                color: theme.colors.color8 || Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.68)
                                            }
                                        }

                                        Label {
                                            text: win.formatSavedDate(modelData.savedTime)
                                            font.pixelSize: 12
                                            color: theme.colors.color8 || Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.68)
                                        }
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            queueList.currentIndex = index
                                            if (modelData.id)
                                                backend.openDoc(modelData.id)
                                        }
                                    }
                                }
                            }

                            Label {
                                objectName: "emptyQueueLabel"
                                anchors.centerIn: parent
                                visible: backend.queueState === "ready" && backend.queueItemCount === 0
                                text: backend.queueLocation === "feed"
                                    ? qsTr("No unseen feed items from the last 14 days.")
                                    : qsTr("Nothing here.")
                                color: theme.colors.color8 || Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.7)
                            }
                        }
                    }

                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("↑ ↓ pick · Return read · R refresh · T theme · ? shortcuts · Q quit")
                        font.pixelSize: 12
                        color: theme.colors.color8 || Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.68)
                    }
                }
            }

            // Mode 1: Loading
            Item {
                id: loadingPage

                ColumnLayout {
                    anchors.centerIn: parent
                    spacing: 16

                    BusyIndicator {
                        Layout.alignment: Qt.AlignHCenter
                        running: backend.mode === "loading"
                    }

                    Label {
                        objectName: "loadingLabel"
                        Layout.alignment: Qt.AlignHCenter
                        text: backend.loadingMessage || qsTr("Loading…")
                        color: theme.foreground
                    }

                    Button {
                        objectName: "cancelLoadingButton"
                        Layout.alignment: Qt.AlignHCenter
                        flat: true
                        focusPolicy: Qt.NoFocus
                        Material.roundedScale: theme.radius
                        text: qsTr("Cancel Loading")
                        onClicked: backend.backToQueue()
                    }
                }
            }

            // Mode 2: Two-up Article Reader
            Item {
                id: articlePage

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    // Lazy-loaded WebEngineView so startup stays instant and
                    // offscreen queue tests never spin up Chromium.
                    Loader {
                        id: spreadLoader
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        active: backend.mode === "article" || backend.hasPendingExtraction
                        source: "qrc:/SpreadView.qml"
                    }

                    Connections {
                        target: backend
                        function onSpreadCommandRequested(cmd) { win.handleSpreadCommand(cmd) }
                    }

                    // Native reading footer bar
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 60
                        color: win.readingPalette.bg

                        ColumnLayout {
                            anchors.fill: parent
                            spacing: 0

                            Label {
                                objectName: "actionFeedback"
                                visible: backend.actionFeedback !== ""
                                Layout.alignment: Qt.AlignHCenter
                                text: backend.actionFeedback
                                font.pixelSize: 12
                                color: backend.actionFeedbackIsError
                                    ? (theme.colors.red || "#e05252")
                                    : win.readingPalette.muted
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Layout.leftMargin: 18
                                Layout.rightMargin: 18
                                spacing: 10

                                Button {
                                    objectName: "backButton"
                                    flat: true
                                    focusPolicy: Qt.NoFocus
                                    Material.roundedScale: theme.radius
                                    text: qsTr("Back to Queue")
                                    contentItem: Label {
                                        text: qsTr("Back to Queue")
                                        color: win.readingPalette.fg
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    onClicked: backend.backToQueue()
                                }

                                Item { Layout.fillWidth: true }

                                Button {
                                    objectName: "prevButton"
                                    flat: true
                                    focusPolicy: Qt.NoFocus
                                    enabled: backend.currentPage > 1
                                    Material.roundedScale: theme.radius
                                    text: "←"
                                    contentItem: Label {
                                        text: "←"
                                        font.pixelSize: 17
                                        color: win.readingPalette.fg
                                        opacity: parent.enabled ? 1.0 : 0.35
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    onClicked: backend.requestSpreadGo(-1)
                                }

                                Label {
                                    objectName: "pageStatus"
                                    text: backend.currentPage + " / " + backend.totalPages
                                    color: win.readingPalette.muted
                                    font.pixelSize: 13
                                }

                                Button {
                                    objectName: "nextButton"
                                    flat: true
                                    focusPolicy: Qt.NoFocus
                                    enabled: backend.currentPage < backend.totalPages
                                    Material.roundedScale: theme.radius
                                    text: "→"
                                    contentItem: Label {
                                        text: "→"
                                        font.pixelSize: 17
                                        color: win.readingPalette.fg
                                        opacity: parent.enabled ? 1.0 : 0.35
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    onClicked: backend.requestSpreadGo(1)
                                }

                                Item { Layout.fillWidth: true }

                                Button {
                                    id: saveLaterButton
                                    objectName: "saveLaterButton"
                                    visible: backend.currentDocId !== "" && backend.currentDocLocation === "feed"
                                    enabled: !backend.actionInFlight
                                    focusPolicy: Qt.NoFocus
                                    Material.roundedScale: theme.radius
                                    text: qsTr("Save to Later (S)")
                                    onClicked: backend.saveCurrentToLater()
                                }

                                Button {
                                    id: markReadButton
                                    objectName: "markReadButton"
                                    visible: backend.currentDocId !== "" && backend.isLastSpread
                                    enabled: !backend.actionInFlight
                                    highlighted: true
                                    focusPolicy: Qt.NoFocus
                                    Material.roundedScale: theme.radius
                                    text: qsTr("Mark as read (A)")
                                    contentItem: Label {
                                        text: markReadButton.text
                                        font: markReadButton.font
                                        color: theme.accentForeground
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    onClicked: backend.archiveCurrent(true)
                                }

                                Button {
                                    flat: true
                                    focusPolicy: Qt.NoFocus
                                    Material.roundedScale: theme.radius
                                    text: "?"
                                    contentItem: Label {
                                        text: "?"
                                        color: win.readingPalette.fg
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    onClicked: help.open()
                                }
                            }

                            // Thin reading progress bar
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 2
                                color: "transparent"

                                Rectangle {
                                    height: parent.height
                                    width: backend.totalPages > 1
                                        ? parent.width * ((backend.currentPage - 1) / (backend.totalPages - 1))
                                        : parent.width
                                    color: win.readingPalette.muted
                                    opacity: 0.55
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection || theme.accent
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                text: qsTr("Keyboard shortcuts")
                font.bold: true
                font.pixelSize: 16
                Layout.bottomMargin: 6
            }

            Repeater {
                model: [
                    { keys: "N / O", action: qsTr("Read newest or oldest save") },
                    { keys: "X / S", action: qsTr("Alternate ends or pick a random item") },
                    { keys: "→ / Space", action: qsTr("Next spread") },
                    { keys: "← / ⇧Space", action: qsTr("Previous spread") },
                    { keys: "Home / End", action: qsTr("First or last spread") },
                    { keys: "+ / − / 0", action: qsTr("Adjust or reset text size") },
                    { keys: "T / F", action: qsTr("Cycle theme or toggle serif/sans") },
                    { keys: "O", action: qsTr("Open original in browser") },
                    { keys: "A", action: qsTr("Archive (or mark Feed item seen)") },
                    { keys: "S", action: qsTr("Save a Feed item to Later") },
                    { keys: "Ctrl+L", action: qsTr("Focus URL bar") },
                    { keys: "Esc / Ctrl+[", action: qsTr("Back to queue") },
                    { keys: "F11", action: qsTr("Toggle full screen") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 110
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }
}
