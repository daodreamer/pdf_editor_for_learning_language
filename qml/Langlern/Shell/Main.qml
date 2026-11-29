pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts

ApplicationWindow {
    id: window
    required property ShellState shell
    signal probeAcknowledged()
    onProbeAcknowledged: shell.acknowledgeProbe()
    property bool probeEnabled: false
    readonly property string themeLabel: [qsTr("跟随系统"), qsTr("浅色"), qsTr("深色")][shell.themeMode]
    width: 1440
    height: 900
    minimumWidth: 640
    minimumHeight: 480
    title: shell.selectedName.length > 0 ? qsTr("%1 — LinguaPDF").arg(shell.selectedName) : "LinguaPDF"
    color: shellTheme.canvas
    onClosing: function(close) {
        offline.stopSpeaking()
        workspace.updateProgress(window.shell.selectedUrl, window.shell.pageCount, window.shell.currentPage)
        if (!window.shell.shutdownComplete) {
            close.accepted = false
            window.shell.beginShutdown()
        }
    }
    Connections {
        target: window.shell
        function onShutdownChanged(): void { if (window.shell.shutdownComplete) window.close() }
    }
    font.pixelSize: 14
    palette.window: shellTheme.surface
    palette.windowText: shellTheme.text
    palette.base: shellTheme.surface
    palette.text: shellTheme.text
    palette.button: shellTheme.surface
    palette.buttonText: shellTheme.text
    palette.highlight: shellTheme.accent
    palette.highlightedText: shellTheme.surface

    Theme { id: shellTheme; dark: window.shell.dark; paper: workspace.paper }
    // Native title bar takes the ground colour, so the caption reads as part of the shell.
    WindowChrome {
        objectName: "windowChrome"
        window: window
        caption: shellTheme.canvas; text: shellTheme.text; border: shellTheme.canvas
        dark: shellTheme.dark
    }
    WorkspaceState { id: workspace }
    // The last text style the user picked is the style of every new answer, also after restart.
    Component.onCompleted: {
        // Read everything first: each assignment writes the model's current style back.
        const notes = window.shell.annotations
        const saved = { size: workspace.textSize, color: workspace.textColor, bold: workspace.textBold, italic: workspace.textItalic }
        window.shell.checkMarkStyle = workspace.checkMark
        window.shell.ocrBookEnabled = workspace.ocrBook
        notes.defaultFontSize = saved.size
        notes.defaultTextColor = saved.color
        notes.defaultBold = saved.bold
        notes.defaultItalic = saved.italic
    }
    Connections {
        target: window.shell.annotations
        function onDefaultFontSizeChanged(): void { workspace.textSize = window.shell.annotations.defaultFontSize }
        function onDefaultTextStyleChanged(): void {
            const notes = window.shell.annotations
            workspace.textColor = notes.defaultTextColor.toString()
            workspace.textBold = notes.defaultBold
            workspace.textItalic = notes.defaultItalic
        }
    }
    Connections { target: window.shell; function onCheckMarkStyleChanged(): void { workspace.checkMark = window.shell.checkMarkStyle } }
    // Background whole-book OCR switch: saved preference <-> ShellState (both setters ignore equal values).
    Connections { target: window.shell; function onOcrBookChanged(): void { workspace.ocrBook = window.shell.ocrBookEnabled } }
    Connections { target: workspace; function onPreferencesChanged(): void { window.shell.ocrBookEnabled = workspace.ocrBook } }
    OfflineServices { id: offline }
    // System keyboard follows the document language while LinguaPDF is the active app.
    InputSourceSwitcher {
        id: inputSources
        objectName: "inputSources"
        language: window.shell.documentLanguage
        documentOpen: window.shell.pageCount > 0
        switching: workspace.inputSwitching
        choices: workspace.inputChoices
    }
    Connections {
        target: window.shell
        property var previousSession: window.shell.sessionId
        function onSelectionChanged(): void {
            if (previousSession !== window.shell.sessionId) {
                previousSession = window.shell.sessionId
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
    Action {
        id: closeAction
        text: qsTr("关闭文档")
        shortcut: "Ctrl+W"
        enabled: window.shell.selectedName.length > 0
        onTriggered: window.shell.clearSelection()
    }
    Action {
        id: themeAction
        text: window.themeLabel
        shortcut: "Ctrl+Shift+L"
        onTriggered: window.shell.cycleTheme()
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
                onAccepted: {
                    window.shell.selectFile(selectedFile)
                }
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
                onAccepted: { window.shell.exportPdf(selectedFile, exportSheet.includeHidden); exportLoader.active = false }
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
        readonly property int hidden: visible ? window.shell.annotations.hiddenTotal() : 0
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
    Shortcut { sequences: [StandardKey.Save]; onActivated: window.shell.saveNow() }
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
                            ? qsTr("文件\n⌘O  打开 PDF    ⌘W  关闭文档    ⌘S  保存\n⌘,  外观与布局    ⌘Q  退出\n\n阅读与缩放\n滚动 / 空格 / ⇧空格 / PageUp·PageDown  翻屏\n↑ ↓  滚动    ← →  上一页 / 下一页（放大时左右平移）\n⌘↑ / ⌘↓  首页 / 末页    ⌘⌥G  跳到页码\n⌘+滚动 / 触控板双指捏合  以指针为中心缩放\n⌘+ / ⌘−  放大 / 缩小    ⌘0  适应页宽\n⌃⌘F  全屏    ⌘M  最小化\n\n搜索\n⌘F  搜索全书（原文与识别文字）\n↩ / ⇧↩ 或 ⌘G / ⇧⌘G  下一处 / 上一处    Esc  关闭搜索\n\n编辑\n⌘Z / ⇧⌘Z  撤销 / 重做（编辑时为文字历史）\n⌘C  复制选中原文\n⇧⌘A  自动：空白输入 / 原文拖选\n⇧⌘S / ⇧⌘T  原文选择 / 输入答案\n⇧⌘P / ⇧⌘E / ⇧⌘M  画笔 / 整笔擦除 / 移动笔迹\n⇧⌘L  切换主题\nEsc / ⌘↩  完成文字编辑\n⌘⌦（fn+⌘+Delete）  删除选中文字框\nDelete  删除选中笔迹\n\n重做练习\nH / ⇧H  隐藏或显示本页 / 全书答案（只影响显示）\n··· → 练习轮次  开始新一轮、对照、恢复历史轮次\n\n答案自动保存在本机。导出时使用新的 PDF 文件名。\n⌘?  快捷键    Tab / ⇧Tab  切换焦点")
                            : qsTr("文件\nCtrl+O  打开 PDF    Ctrl+W / Ctrl+F4  关闭文档    Ctrl+S  保存\nCtrl+,  外观与布局    Ctrl+Q  退出\n\n阅读与缩放\n滚轮 / 空格 / Shift+空格 / PageUp·PageDown  翻屏\n↑ ↓  滚动    ← →  上一页 / 下一页（放大时左右平移）\nHome / End（Ctrl+Home / Ctrl+End）  首页 / 末页    Ctrl+G  跳到页码\nCtrl+滚轮 / 触控板双指捏合  以指针为中心缩放\nCtrl++ / Ctrl+−  放大 / 缩小    Ctrl+0  适应页宽\nF11  全屏\n\n搜索\nCtrl+F  搜索全书（原文与识别文字）\nEnter / Shift+Enter 或 F3 / Shift+F3  下一处 / 上一处    Esc  关闭搜索\n\n编辑\nCtrl+Z / Ctrl+Y  撤销 / 重做（编辑时为文字历史）\nCtrl+C  复制选中原文\nCtrl+Shift+A  自动：空白输入 / 原文拖选\nCtrl+Shift+S / T  原文选择 / 输入答案\nCtrl+Shift+P / E / M  画笔 / 整笔擦除 / 移动笔迹\nCtrl+Shift+L  切换主题\nEsc / Ctrl+Enter  完成文字编辑\nCtrl+Delete  删除选中文字框\nDelete  删除选中笔迹\n\n重做练习\nH / Shift+H  隐藏或显示本页 / 全书答案（只影响显示）\n··· → 练习轮次  开始新一轮、对照、恢复历史轮次\n\n答案自动保存在本机。导出时使用新的 PDF 文件名。\nF1  快捷键    Tab / Shift+Tab  切换焦点"))
                        lineHeight: 1.6
                        wrapMode: Text.WordWrap
                        color: shellTheme.text
                    }
                }
            }
        }
    }

    WorkspaceFrame {
        anchors.fill: parent
        shell: window.shell
        theme: shellTheme
        workspace: workspace
        services: offline
        inputSources: inputSources
        onOpenRequested: window.chooseFile()
        onExportRequested: exportSheet.open()
        onShortcutsRequested: helpLoader.active = true
    }
}
