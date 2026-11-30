pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts

ApplicationWindow {
    id: window
    // The window's first tab. Tabs are ShellStates (one document each) in `tabs`; `current` is the
    // one in front. With a hub (the application) windows share one workspace, open new tabs and
    // move tabs between windows; without one (tests) the window has its first tab only.
    required property ShellState shell
    property AppHub hub: null
    readonly property ShellState current: tabs.current ? tabs.current : shell
    readonly property WorkspaceState workspace: hub ? hub.workspace : ownWorkspace.item
    signal probeAcknowledged()
    onProbeAcknowledged: current.acknowledgeProbe()
    property bool probeEnabled: false
    readonly property string themeLabel: [qsTr("跟随系统"), qsTr("浅色"), qsTr("深色")][current.themeMode]
    width: 1440
    height: 900
    minimumWidth: 640
    minimumHeight: 480
    title: current.selectedName.length > 0 ? qsTr("%1 — LinguaPDF").arg(current.selectedName) : "LinguaPDF"
    color: shellTheme.canvas
    DocumentTabs { id: tabs; objectName: "documentTabs" }
    Loader { id: ownWorkspace; active: !window.hub; sourceComponent: Component { WorkspaceState {} } }
    Component.onCompleted: {
        tabs.insert(0, shell, true)
        if (hub) hub.registerWindow(window, tabs)
    }
    // Closing the window closes every tab: each saves its practice and closes its document in the
    // background; the window closes once all are done.
    onClosing: function(close) {
        offline.stopSpeaking()
        let pending = false
        for (let i = 0; i < tabs.count; ++i) {
            const tab = tabs.at(i)
            if (tab.pageCount > 0) window.workspace.updateProgress(tab.selectedUrl, tab.pageCount, tab.currentPage)
            if (!tab.shutdownComplete) { pending = true; tab.beginShutdown() }
        }
        if (pending) { close.accepted = false; return }
        if (hub) hub.windowClosed(window)
    }
    function tabClosed(): void {
        for (let i = 0; i < tabs.count; ++i) if (!tabs.at(i).shutdownComplete) return
        window.close()
    }
    // Where a PDF goes from this window: the tab already showing it, this window's empty front tab,
    // or a new tab here.
    function openUrl(url: url, page: int): void {
        if (hub) hub.openUrl(url, tabs, page)
        else if (tabPages.count > 0) (tabPages.itemAt(0) as WorkspaceFrame).load(url, page)
    }
    function closeTab(index: int): void {
        if (hub) hub.closeTab(tabs, index)
        else { const tab = tabs.at(index); if (tab) tab.clearSelection() }
    }
    function newTab(): void { if (hub) hub.newTab(tabs) }
    function stepTab(step: int): void {
        if (tabs.count > 1) tabs.currentIndex = (tabs.currentIndex + step + tabs.count) % tabs.count
    }
    Connections {
        target: tabs
        function onOpenRequested(shell: ShellState, url: url, page: int): void {
            const index = tabs.indexOf(shell)
            const frame = index >= 0 ? tabPages.itemAt(index) as WorkspaceFrame : null
            if (frame) frame.load(url, page)
        }
        function onCurrentChanged(): void {
            if (window.current.pageCount > 0) window.workspace.document = String(window.current.selectedUrl)
        }
    }
    onActiveChanged: if (active && current.pageCount > 0) workspace.document = String(current.selectedUrl)
    font.pixelSize: 14
    palette.window: shellTheme.surface
    palette.windowText: shellTheme.text
    palette.base: shellTheme.surface
    palette.text: shellTheme.text
    palette.button: shellTheme.surface
    palette.buttonText: shellTheme.text
    palette.highlight: shellTheme.accent
    palette.highlightedText: shellTheme.surface

    Theme { id: shellTheme; dark: window.current.dark; paper: window.workspace ? window.workspace.paper : false }
    // Native title bar takes the ground colour, so the caption reads as part of the shell.
    WindowChrome {
        objectName: "windowChrome"
        window: window
        caption: shellTheme.canvas; text: shellTheme.text; border: shellTheme.canvas
        dark: shellTheme.dark
    }
    OfflineServices { id: offline }
    // System keyboard follows the document language while LinguaPDF is the active app.
    InputSourceSwitcher {
        id: inputSources
        objectName: "inputSources"
        language: window.current.documentLanguage
        // With several LinguaPDF windows only the active one switches the keyboard.
        documentOpen: window.current.pageCount > 0 && (!window.hub || window.hub.windowCount < 2 || window.active)
        switching: window.workspace.inputSwitching
        choices: window.workspace.inputChoices
    }
    Connections {
        target: window.current
        property var previousSession: window.current.sessionId
        function onSelectionChanged(): void {
            if (previousSession !== window.current.sessionId) {
                previousSession = window.current.sessionId
                offline.invalidate()
            }
        }
    }

    Action {
        id: openAction
        text: qsTr("选择 PDF…")
        shortcut: StandardKey.Open
        onTriggered: window.chooseFile()
    }
    // ⌘W / Ctrl+W closes the tab in front; the last tab only closes its document.
    Action {
        id: closeAction
        text: qsTr("关闭标签页")
        shortcut: "Ctrl+W"
        enabled: tabs.count > 1 || window.current.selectedName.length > 0
        onTriggered: window.closeTab(tabs.currentIndex)
    }
    Action {
        id: themeAction
        text: window.themeLabel
        shortcut: "Ctrl+Shift+L"
        onTriggered: window.current.cycleTheme()
    }
    // Tabs and windows: ⌘T / Ctrl+T new tab, ⌘N / Ctrl+N new window; next / previous tab with
    // ⌃Tab / ⌃⇧Tab and ⇧⌘] / ⇧⌘[ on macOS, Ctrl+Tab / Ctrl+Shift+Tab and Ctrl+PgDn / Ctrl+PgUp on Windows.
    Shortcut { objectName: "newTabShortcut"; sequence: "Ctrl+T"; enabled: window.hub !== null; onActivated: window.newTab() }
    Shortcut { objectName: "newWindowShortcut"; sequence: "Ctrl+N"; enabled: window.hub !== null; onActivated: window.hub.newWindow() }
    Shortcut {
        sequences: window.mac ? ["Meta+Tab", "Ctrl+Shift+]", "Ctrl+}"] : ["Ctrl+Tab", "Ctrl+PgDown"]
        enabled: tabs.count > 1; onActivated: window.stepTab(1)
    }
    Shortcut {
        sequences: window.mac ? ["Meta+Shift+Tab", "Ctrl+Shift+[", "Ctrl+{"] : ["Ctrl+Shift+Tab", "Ctrl+PgUp"]
        enabled: tabs.count > 1; onActivated: window.stepTab(-1)
    }
    Action {
        id: helpAction
        text: qsTr("快捷键")
        shortcut: "F1"
        onTriggered: helpLoader.active = true
    }
    Shortcut { sequences: [StandardKey.Quit]; onActivated: window.close() }
    // Platform window conventions: ⌃⌘F / F11 full screen, ⌘M minimise and ⌘? help on macOS,
    // Ctrl+F4 closes the document on Windows (Ctrl+W comes from closeAction).
    readonly property bool mac: Qt.platform.os === "osx"
    Shortcut {
        sequences: [StandardKey.FullScreen]
        onActivated: window.visibility = window.visibility === Window.FullScreen ? Window.Windowed : Window.FullScreen
    }
    Shortcut { sequence: "Ctrl+M"; enabled: window.mac; onActivated: window.showMinimized() }
    Shortcut { sequences: [StandardKey.HelpContents]; enabled: window.mac; onActivated: helpLoader.active = true }
    Shortcut { sequence: "Ctrl+F4"; enabled: !window.mac && closeAction.enabled; onActivated: closeAction.trigger() }
    Shortcut { sequence: "F6"; enabled: window.probeEnabled; onActivated: window.probeAcknowledged() }

    function chooseFile(): void {
        if (fileLoader.status === Loader.Ready)
            (fileLoader.item as FileDialog).open()
        else
            fileLoader.active = true
    }

    Loader {
        id: fileLoader
        objectName: "fileLoader"
        active: false
        sourceComponent: Component {
            FileDialog {
                title: qsTr("选择本地 PDF")
                fileMode: FileDialog.OpenFile
                nameFilters: [qsTr("PDF 文件 (*.pdf)"), qsTr("所有文件 (*)")]
                Component.onCompleted: open()
                onAccepted: window.openUrl(selectedFile, 0)
            }
        }
    }
    Loader {
        id: exportLoader
        active: false
        sourceComponent: Component {
            FileDialog {
                title: qsTr("导出为新 PDF（请选择未使用的文件名）")
                fileMode: FileDialog.SaveFile
                nameFilters: [qsTr("PDF 文件 (*.pdf)")]
                defaultSuffix: "pdf"
                Component.onCompleted: open()
                onAccepted: { window.current.exportPdf(selectedFile, exportSheet.includeHidden); exportLoader.active = false }
                onRejected: exportLoader.active = false
            }
        }
    }
    // What an export contains, said before the file dialog: the current round of every page,
    // hidden answers included by default (hiding is a view state, not a deletion).
    Popup {
        id: exportSheet
        objectName: "exportSheet"
        property bool includeHidden: true
        readonly property int hidden: visible ? window.current.annotations.hiddenTotal() : 0
        parent: Overlay.overlay; anchors.centerIn: parent; width: Math.min(420, parent ? parent.width - 32 : 420); padding: 22; modal: true
        onAboutToShow: includeHidden = true
        background: Rectangle { readonly property bool blocksInkInput: true; radius: 24; color: shellTheme.card; border.color: shellTheme.line }
        contentItem: ColumnLayout {
            spacing: 12
            Label { text: qsTr("导出新 PDF"); font.pixelSize: 20; font.bold: true; color: shellTheme.text }
            Label {
                objectName: "exportSummary"
                Layout.fillWidth: true; wrapMode: Text.Wrap; color: shellTheme.text
                text: qsTr("导出每页当前轮的文字答案、笔迹和批改标记；归档的历史练习轮次不导出。原 PDF 保持不变，请选择一个新的文件名。")
            }
            DesignSwitch {
                objectName: "exportIncludeHidden"; theme: shellTheme
                visible: exportSheet.hidden > 0
                text: qsTr("包含已隐藏的答案（%1 处）").arg(exportSheet.hidden)
                checked: exportSheet.includeHidden
                onToggled: exportSheet.includeHidden = checked
            }
            Label {
                visible: exportSheet.hidden > 0
                Layout.fillWidth: true; wrapMode: Text.Wrap; color: shellTheme.muted; font.pixelSize: 12
                text: exportSheet.includeHidden ? qsTr("隐藏只影响屏幕显示，默认照常导出这些答案。")
                                                : qsTr("这些答案不会出现在导出的 PDF 中，但仍保存在本机练习里。")
            }
            RowLayout {
                Layout.fillWidth: true; spacing: 8
                Item { Layout.fillWidth: true }
                DesignButton { theme: shellTheme; text: qsTr("取消"); onClicked: exportSheet.close() }
                DesignButton {
                    objectName: "exportChooseFile"; theme: shellTheme; primary: true; text: qsTr("选择文件名…")
                    onClicked: { exportSheet.close(); exportLoader.active = true }
                }
            }
        }
    }
    Shortcut { sequences: [StandardKey.Save]; onActivated: window.current.saveNow() }
    Loader {
        id: helpLoader
        objectName: "helpLoader"
        active: false
        sourceComponent: Component {
            Dialog {
                parent: window.contentItem
                anchors.centerIn: parent
                width: Math.min(460, window.width - 48)
                title: qsTr("快捷键")
                modal: true
                standardButtons: Dialog.Ok
                Component.onCompleted: open()
                onClosed: helpLoader.active = false
                padding: 24
                background: Rectangle { radius: 24; color: shellTheme.card; border.color: shellTheme.line }
                contentItem: ScrollView {
                    implicitHeight: Math.min(400, window.height - 180)
                    clip: true
                    Label {
                        width: parent.width
                        // Qt maps "Ctrl" shortcuts and Qt.ControlModifier to Command on macOS.
                        readonly property bool mac: Qt.platform.os === "osx"
                        readonly property string mod: mac ? "⌘" : "Ctrl+"
                        text: (mac
                            ? qsTr("文件\n⌘O  打开 PDF    ⌘W  关闭标签页    ⌘S  保存\n⌘T  新建标签页    ⌘N  新建窗口    ⌃Tab / ⌃⇧Tab  下一个 / 上一个标签页\n把标签页拖出标签栏：在新窗口中显示；拖到另一个窗口：并入它的标签页\n⌘,  外观与布局    ⌘Q  退出\n\n阅读与缩放\n滚动 / 空格 / ⇧空格 / PageUp·PageDown  翻屏\n↑ ↓  滚动    ← →  上一页 / 下一页（放大时左右平移）\n⌘↑ / ⌘↓  首页 / 末页    ⌘⌥G  跳到页码\n⌘+滚动 / 触控板双指捏合  以指针为中心缩放\n⌘+ / ⌘−  放大 / 缩小    ⌘0  适应页宽\n⌃⌘F  全屏    ⌘M  最小化\n\n搜索\n⌘F  搜索全书（原文与识别文字）\n↩ / ⇧↩ 或 ⌘G / ⇧⌘G  下一处 / 上一处    Esc  关闭搜索\n\n编辑\n⌘Z / ⇧⌘Z  撤销 / 重做（编辑时为文字历史）\n⌘C  复制选中原文\n⇧⌘A  自动：空白输入 / 原文拖选\n⇧⌘S / ⇧⌘T  原文选择 / 输入答案\n⇧⌘P / ⇧⌘E / ⇧⌘M  画笔 / 整笔擦除 / 移动笔迹\n⇧⌘L  切换主题\nEsc / ⌘↩  完成文字编辑\n⌘⌦（fn+⌘+Delete）  删除选中文字框\nDelete  删除选中笔迹\n\n重做练习\nH / ⇧H  隐藏或显示本页 / 全书答案（只影响显示）\n··· → 练习轮次  开始新一轮、对照、恢复历史轮次\n\n答案自动保存在本机。导出时使用新的 PDF 文件名。\n⌘?  快捷键    Tab / ⇧Tab  切换焦点")
                            : qsTr("文件\nCtrl+O  打开 PDF    Ctrl+W / Ctrl+F4  关闭标签页    Ctrl+S  保存\nCtrl+T  新建标签页    Ctrl+N  新建窗口    Ctrl+Tab / Ctrl+Shift+Tab  下一个 / 上一个标签页\n把标签页拖出标签栏：在新窗口中显示；拖到另一个窗口：并入它的标签页\nCtrl+,  外观与布局    Ctrl+Q  退出\n\n阅读与缩放\n滚轮 / 空格 / Shift+空格 / PageUp·PageDown  翻屏\n↑ ↓  滚动    ← →  上一页 / 下一页（放大时左右平移）\nHome / End（Ctrl+Home / Ctrl+End）  首页 / 末页    Ctrl+G  跳到页码\nCtrl+滚轮 / 触控板双指捏合  以指针为中心缩放\nCtrl++ / Ctrl+−  放大 / 缩小    Ctrl+0  适应页宽\nF11  全屏\n\n搜索\nCtrl+F  搜索全书（原文与识别文字）\nEnter / Shift+Enter 或 F3 / Shift+F3  下一处 / 上一处    Esc  关闭搜索\n\n编辑\nCtrl+Z / Ctrl+Y  撤销 / 重做（编辑时为文字历史）\nCtrl+C  复制选中原文\nCtrl+Shift+A  自动：空白输入 / 原文拖选\nCtrl+Shift+S / T  原文选择 / 输入答案\nCtrl+Shift+P / E / M  画笔 / 整笔擦除 / 移动笔迹\nCtrl+Shift+L  切换主题\nEsc / Ctrl+Enter  完成文字编辑\nCtrl+Delete  删除选中文字框\nDelete  删除选中笔迹\n\n重做练习\nH / Shift+H  隐藏或显示本页 / 全书答案（只影响显示）\n··· → 练习轮次  开始新一轮、对照、恢复历史轮次\n\n答案自动保存在本机。导出时使用新的 PDF 文件名。\nF1  快捷键    Tab / Shift+Tab  切换焦点"))
                        lineHeight: 1.6
                        wrapMode: Text.WordWrap
                        color: shellTheme.text
                    }
                }
            }
        }
    }

    TabStrip {
        id: tabStrip
        anchors { left: parent.left; right: parent.right; top: parent.top }
        // Like Preview and Finder: the strip appears once a window has a second tab, and whenever
        // several windows are open (so a window's only tab can be dragged into another window).
        visible: tabs.count > 1 || (window.hub !== null && window.hub.windowCount > 1)
        otherWindows: window.hub !== null && window.hub.windowCount > 1
        height: visible ? implicitHeight : 0
        tabs: tabs
        theme: shellTheme
        onCloseRequested: function(index) { window.closeTab(index) }
        onNewTabRequested: window.newTab()
        onDetachRequested: function(index, global) { if (window.hub) window.hub.dropTab(tabs, index, global) }
        onDragMoved: function(global) { if (window.hub) window.hub.dragTab(tabs, global) }
        onDragEnded: if (window.hub) window.hub.dragTab(null, Qt.point(0, 0))
    }
    // One page per tab. Background tabs stay alive (instant switching, no reopening) but hidden:
    // their shortcuts are disabled and their ShellState is in background mode (DocumentTabs).
    Item {
        id: tabArea
        anchors { left: parent.left; right: parent.right; top: tabStrip.bottom; bottom: parent.bottom }
        Repeater {
            id: tabPages
            model: tabs
            delegate: WorkspaceFrame {
                id: page
                required property int index
                anchors.fill: parent
                visible: index === tabs.currentIndex
                theme: shellTheme
                workspace: window.workspace
                services: offline
                inputSources: inputSources
                routed: window.hub !== null
                onBookRequested: function(url, pageNumber) { window.openUrl(url, pageNumber) }
                onOpenRequested: window.chooseFile()
                onExportRequested: exportSheet.open()
                onShortcutsRequested: helpLoader.active = true
                onCloseRequested: window.closeTab(page.index)
                Connections {
                    target: page.shell
                    function onShutdownChanged(): void { if (page.shell.shutdownComplete) window.tabClosed() }
                }
            }
        }
    }
}
