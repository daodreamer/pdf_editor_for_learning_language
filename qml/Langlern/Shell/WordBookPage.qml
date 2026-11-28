pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts

// Word book: the list on the left, today's review card on the right. Scheduling, limits and the
// queue order live in WorkspaceState (docs/WORD_REVIEW.md); this page only shows and forwards.
// Keys while no text field has focus: Space show/hide meaning, 1/2/3 grade, R speak word,
// Shift+R speak sentence, O or Enter open the page, E edit meaning, Delete remove, Esc leave editing.
ColumnLayout {
    id: page
    objectName: "wordBookPage"
    required property Theme theme
    required property WorkspaceState workspace
    required property OfflineServices services
    signal openSource(var book)
    property int filter: 0
    property string selectedId: ""
    property bool revealed: false
    property string editingId: ""
    property string sourceError: ""
    readonly property var card: { page.workspace.words; const w = selectedId.length ? page.workspace.word(selectedId) : null; return w && w.word ? w : null }
    readonly property var today: page.workspace.reviewToday
    readonly property var filtered: { page.workspace.words; page.today; return page.workspace.wordList(page.filter) }
    readonly property var preview: { page.workspace.words; return page.card ? page.workspace.gradePreview(page.selectedId) : [] }
    // Keyboard shortcuts stay off while the user types in the meaning editor or a dialog is open.
    readonly property bool keys: page.visible && !meaning.activeFocus && !limits.opened && !confirmRemove.opened && !exportMenu.opened
    spacing: 0
    // Words and source sentences use the system serif, so the language itself stands out from the interface.
    readonly property string serif: "Georgia"
    function locale(word: var): string { return word && word.lang === "en" ? "en-US" : "fr-FR" }
    function span(hint: var): string {
        if (!hint) return ""
        if (hint.days > 0) return qsTr("%1 天").arg(hint.days)
        const minutes = Math.max(1, Math.round(hint.seconds / 60))
        return minutes < 60 ? qsTr("%1 分钟").arg(minutes) : qsTr("%1 小时").arg(Math.round(minutes / 60))
    }
    function commitMeaning(): void {
        if (editingId.length === 0) return
        const id = editingId
        editingId = ""
        workspace.editMeaning(id, meaning.text)
    }
    function selectCard(id: string): void { commitMeaning(); selectedId = id; revealed = false; sourceError = "" }
    Component.onDestruction: commitMeaning()
    function nextDue(): void {
        commitMeaning()
        revealed = false
        sourceError = ""
        selectedId = workspace.nextCard()
    }
    function grade(value: int): void {
        if (!card) return
        commitMeaning()
        workspace.grade(selectedId, value)
        nextDue()
    }
    function speakWord(): void { if (card) services.speak(card.word, locale(card)) }
    function speakSentence(): void { if (card && card.context.length) services.speak(card.context, locale(card)) }
    function openCard(): void {
        if (!card) return
        if (!workspace.sourceAvailable(card.url)) { sourceError = qsTr("找不到原教材文件：%1").arg(card.source || card.url); return }
        commitMeaning()
        openSource({url: card.url, page: card.page})
    }
    function editMeaning(): void { if (!card) return; revealed = true; Qt.callLater(() => meaning.forceActiveFocus()) }
    Component.onCompleted: nextDue()
    // A learning card fell due (or the review day changed) while nothing was on screen.
    Connections { target: page.workspace; function onReviewChanged(): void { if (!page.card) page.selectedId = page.workspace.nextCard() } }
    Shortcut { sequence: "Space"; enabled: page.keys && page.card !== null; onActivated: page.revealed = !page.revealed }
    Shortcut { sequence: "1"; enabled: page.keys && page.revealed; onActivated: page.grade(1) }
    Shortcut { sequence: "2"; enabled: page.keys && page.revealed; onActivated: page.grade(2) }
    Shortcut { sequence: "3"; enabled: page.keys && page.revealed; onActivated: page.grade(3) }
    Shortcut { sequence: "R"; enabled: page.keys && page.card !== null; onActivated: page.speakWord() }
    Shortcut { sequence: "Shift+R"; enabled: page.keys && page.card !== null; onActivated: page.speakSentence() }
    Shortcut { sequences: ["O", "Return", "Enter"]; enabled: page.keys && page.card !== null; onActivated: page.openCard() }
    Shortcut { sequence: "E"; enabled: page.keys && page.card !== null; onActivated: page.editMeaning() }
    Shortcut { sequences: [StandardKey.Delete, "Backspace"]; enabled: page.keys && page.card !== null; onActivated: confirmRemove.open() }
    Shortcut { sequence: "Escape"; enabled: page.visible && meaning.activeFocus; onActivated: { page.commitMeaning(); page.forceActiveFocus() } }

    RowLayout {
        Layout.fillWidth: true; Layout.preferredHeight: 76; Layout.leftMargin: 32; Layout.rightMargin: 28; spacing: 10
        Label { text: qsTr("生词本"); font.pixelSize: 24; font.weight: Font.Bold; color: page.theme.text }
        Label { text: String(page.workspace.words.length); color: page.theme.muted; font.pixelSize: 15; Layout.alignment: Qt.AlignBaseline }
        Item { Layout.fillWidth: true }
        DesignButton { objectName: "wordLimitsButton"; theme: page.theme; text: qsTr("每日上限"); focusPolicy: Qt.NoFocus; onClicked: limits.open() }
        DesignButton {
            id: exportButton
            objectName: "wordExportButton"
            theme: page.theme; text: qsTr("导出…"); focusPolicy: Qt.NoFocus; enabled: page.workspace.words.length > 0
            onClicked: exportMenu.open()
            Menu {
                id: exportMenu
                y: exportButton.height + 4
                MenuItem { text: qsTr("CSV（Excel、Numbers）"); onTriggered: { exportDialog.format = "csv"; exportDialog.open() } }
                MenuItem { text: qsTr("Anki（制表符分隔 TSV）"); onTriggered: { exportDialog.format = "anki"; exportDialog.open() } }
            }
        }
        // Segmented filter: one rounded track, the active option lifts to the card colour.
        Rectangle {
            implicitWidth: filters.implicitWidth + 6; implicitHeight: 38; radius: height / 2; color: page.theme.fill
            Row {
                id: filters
                anchors.centerIn: parent
                Repeater {
                    model: [qsTr("全部"), qsTr("待复习"), qsTr("新加入")]
                    AbstractButton {
                        id: option
                        required property int index
                        required property string modelData
                        width: optionLabel.implicitWidth + 32; height: 32; text: modelData
                        focusPolicy: Qt.NoFocus
                        contentItem: Text { id: optionLabel; text: option.text; font.pixelSize: 13; font.weight: page.filter === option.index ? Font.DemiBold : Font.Normal; color: page.filter === option.index ? page.theme.accentText : page.theme.muted; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                        background: Rectangle { radius: height / 2; color: page.filter === option.index ? page.theme.card : "transparent" }
                        onClicked: page.filter = index
                        Accessible.name: text
                    }
                }
            }
        }
    }
    Label {
        objectName: "wordBookStatus"
        Layout.fillWidth: true; Layout.leftMargin: 32; Layout.rightMargin: 28
        visible: text.length > 0; text: exportDialog.status; color: page.theme.muted; font.pixelSize: 12; wrapMode: Text.Wrap; textFormat: Text.PlainText
    }
    RowLayout {
        Layout.fillWidth: true; Layout.fillHeight: true; spacing: 0
        ListView {
            id: words
            objectName: "wordList"
            Layout.preferredWidth: Math.min(360, page.width * 0.38); Layout.fillHeight: true
            Layout.leftMargin: 18; Layout.bottomMargin: 12
            clip: true; reuseItems: true; model: page.filtered; spacing: 3
            // Grading replaces the list; keep the reader's scroll position.
            property real keptY: 0
            onMovementEnded: keptY = contentY
            onModelChanged: { const y = keptY; Qt.callLater(() => { words.contentY = Math.max(0, Math.min(y, words.contentHeight - words.height)) }) }
            ScrollBar.vertical: ScrollBar { onPressedChanged: if (!pressed) words.keptY = words.contentY }
            WheelHandler { onWheel: Qt.callLater(() => { words.keptY = words.contentY }) }
            delegate: Item {
                id: row
                required property var modelData
                required property int index
                width: words.width; height: 88
                Rectangle {
                    anchors.fill: parent; anchors.margins: 4; radius: 18
                    color: page.selectedId === row.modelData.id ? page.theme.tint : rowHover.hovered ? page.theme.fill : "transparent"
                    HoverHandler { id: rowHover }
                    ColumnLayout {
                        anchors.fill: parent; anchors.leftMargin: 16; anchors.rightMargin: 16; anchors.topMargin: 10; anchors.bottomMargin: 10; spacing: 2
                        Label { text: row.modelData.word; font.pixelSize: 17; font.family: page.serif; font.weight: Font.DemiBold; color: page.theme.text; Layout.fillWidth: true; elide: Text.ElideRight; textFormat: Text.PlainText }
                        Label { text: row.modelData.meaning.length ? row.modelData.meaning : qsTr("尚未填写释义"); font.pixelSize: 12; color: page.theme.muted; Layout.fillWidth: true; elide: Text.ElideRight; textFormat: Text.PlainText; maximumLineCount: 1 }
                        Label { text: row.modelData.source + " · p." + row.modelData.page; font.pixelSize: 11; color: page.theme.faint; Layout.fillWidth: true; elide: Text.ElideRight; textFormat: Text.PlainText }
                    }
                    TapHandler { onTapped: page.selectCard(row.modelData.id) }
                    Accessible.role: Accessible.Button; Accessible.name: row.modelData.word
                }
            }
        }
        Rectangle {
            Layout.fillWidth: true; Layout.fillHeight: true; Layout.margins: 12; Layout.topMargin: 0
            radius: 22; color: page.theme.canvas
            Flickable {
                anchors.fill: parent; clip: true
                contentHeight: Math.max(height, column.implicitHeight + 48)
                ColumnLayout {
                    id: column
                    y: Math.max(24, (parent.height - implicitHeight) / 2)
                    x: (parent.width - width) / 2
                    width: Math.min(560, page.width - words.width - 96); spacing: 18
                    // Today's progress: cards done against what is still planned within the limits.
                    ColumnLayout {
                        objectName: "reviewProgress"
                        Layout.fillWidth: true; spacing: 6
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: qsTr("今日复习"); color: page.theme.muted }
                            Item { Layout.fillWidth: true }
                            Label {
                                objectName: "reviewProgressText"
                                text: qsTr("已完成 %1 · 剩余 %2").arg(page.today.done).arg(page.today.remaining)
                                color: page.theme.muted
                            }
                        }
                        Rectangle {
                            Layout.fillWidth: true; implicitHeight: 6; radius: 3; color: page.theme.fill
                            Rectangle {
                                height: parent.height; radius: 3; color: page.theme.accent
                                width: parent.width * (page.today.done + page.today.remaining > 0 ? page.today.done / (page.today.done + page.today.remaining) : 0)
                            }
                        }
                        Label {
                            text: qsTr("新词 %1 · 复习 %2 · 学习中 %3").arg(page.today.newWords).arg(page.today.reviews).arg(page.today.learning + page.today.learningLater)
                            color: page.theme.faint; font.pixelSize: 12
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true; implicitHeight: details.implicitHeight + 64; radius: 32; color: page.theme.card
                        Rectangle { z: -1; anchors.fill: parent; anchors.topMargin: 4; anchors.bottomMargin: -4; radius: parent.radius; color: page.theme.shadow }
                        ColumnLayout {
                            id: details; anchors.fill: parent; anchors.margins: 32; spacing: 16
                            RowLayout {
                                Layout.fillWidth: true; spacing: 14
                                Label {
                                    objectName: "reviewWord"
                                    text: page.card ? page.card.word : page.workspace.words.length === 0 ? qsTr("从阅读中积累生词")
                                        : page.today.learningLater > 0 ? qsTr("稍后还有 %1 个学习中的词").arg(page.today.learningLater) : qsTr("今天的复习完成了")
                                    font.pixelSize: page.width > 900 ? 40 : 26; font.family: page.card ? page.serif : ""; font.weight: Font.DemiBold; color: page.theme.text; Layout.fillWidth: true; wrapMode: Text.Wrap; textFormat: Text.PlainText
                                }
                                DesignButton { theme: page.theme; visible: page.card !== null; text: qsTr("朗读单词  R"); symbol: "speak"; iconOnly: true; selected: true; implicitHeight: 46; focusPolicy: Qt.NoFocus; onClicked: page.speakWord() }
                            }
                            Label {
                                visible: page.card !== null && page.card.form.length > 0
                                text: page.card ? qsTr("原文词形：%1").arg(page.card.form) : ""
                                color: page.theme.muted; font.pixelSize: 13; textFormat: Text.PlainText
                            }
                            Label { visible: !page.card && page.workspace.words.length === 0; text: qsTr("在阅读页选择原文，点击“查词”加入生词本。"); color: page.theme.muted; Layout.fillWidth: true; wrapMode: Text.Wrap }
                            RowLayout {
                                visible: page.card !== null; Layout.fillWidth: true
                                Label { text: qsTr("例句"); color: page.theme.faint; font.pixelSize: 12; Layout.fillWidth: true }
                                DesignButton { theme: page.theme; visible: page.card !== null && page.card.context.length > 0; text: qsTr("朗读例句  ⇧R"); symbol: "speak"; implicitHeight: 28; font.pixelSize: 12; focusPolicy: Qt.NoFocus; onClicked: page.speakSentence() }
                            }
                            Label {
                                objectName: "reviewContext"
                                visible: page.card !== null; Layout.fillWidth: true; padding: 16
                                text: page.card ? (page.card.context.length ? page.workspace.contextHtml(page.card, page.theme.accentText) : qsTr("（没有保存例句）")) : ""
                                textFormat: page.card && page.card.context.length ? Text.StyledText : Text.PlainText
                                wrapMode: Text.Wrap; color: page.theme.text; font.pixelSize: 18; font.family: page.serif; lineHeight: 1.25
                                background: Rectangle { color: page.theme.dark ? page.theme.fill : Qt.lighter(page.theme.fill, 1.03); radius: 18 }
                            }
                            DesignButton {
                                objectName: "reviewSource"
                                visible: page.card !== null; theme: page.theme; Layout.fillWidth: true; focusPolicy: Qt.NoFocus
                                text: page.card ? qsTr("回到原文：%1 · p.%2    O").arg(page.card.source).arg(page.card.page) : ""
                                onClicked: page.openCard()
                            }
                            Label { visible: page.sourceError.length > 0; text: page.sourceError; color: page.theme.danger; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap; textFormat: Text.PlainText }
                            DesignButton { visible: page.card !== null && !page.revealed; theme: page.theme; text: qsTr("显示释义    Space"); selected: true; Layout.fillWidth: true; implicitHeight: 48; focusPolicy: Qt.NoFocus; onClicked: page.revealed = true }
                            TextArea {
                                id: meaning; visible: page.card !== null && page.revealed
                                objectName: "wordMeaningEditor"
                                textFormat: TextEdit.PlainText
                                Layout.fillWidth: true; text: page.card ? page.card.meaning : ""; placeholderText: qsTr("填写释义（E）"); wrapMode: TextEdit.Wrap; color: page.theme.text; font.pixelSize: 19
                                onActiveFocusChanged: { if (activeFocus) page.editingId = page.selectedId; else page.commitMeaning() }
                                leftPadding: 16; rightPadding: 16; topPadding: 12; bottomPadding: 12
                                background: Rectangle { color: page.theme.fill; radius: 18; border.width: meaning.activeFocus ? 2 : 0; border.color: page.theme.accent }
                            }
                            RowLayout {
                                visible: page.card !== null && page.revealed; Layout.fillWidth: true; spacing: 10
                                Repeater {
                                    model: [qsTr("忘了"), qsTr("模糊"), qsTr("记住了")]
                                    DesignButton {
                                        id: gradeButton
                                        required property int index
                                        required property string modelData
                                        objectName: "grade" + (index + 1)
                                        theme: page.theme; primary: index === 2; Layout.fillWidth: true; implicitHeight: 52; focusPolicy: Qt.NoFocus
                                        text: modelData + "  " + (index + 1) + (page.preview.length > index ? "   · " + page.span(page.preview[index]) : "")
                                        onClicked: page.grade(index + 1)
                                        background: Rectangle { radius: height / 2; color: gradeButton.primary ? page.theme.accent : page.theme.fill }
                                    }
                                }
                            }
                            DesignButton { visible: page.card !== null; theme: page.theme; text: qsTr("删除生词"); font.pixelSize: 12; Layout.alignment: Qt.AlignHCenter; focusPolicy: Qt.NoFocus; onClicked: confirmRemove.open() }
                        }
                    }
                    Label {
                        Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter
                        text: qsTr("Space 翻面 · 1/2/3 打分 · R 朗读 · ⇧R 朗读例句 · O 回到原文 · E 编辑释义")
                        color: page.theme.faint; font.pixelSize: 11; wrapMode: Text.Wrap
                    }
                }
            }
        }
    }

    // Dialogs live outside the layout (they are parented to the overlay).
    Item {
        Layout.preferredWidth: 0; Layout.preferredHeight: 0
        Popup {
            id: confirmRemove
            objectName: "confirmRemoveWord"
            parent: Overlay.overlay; anchors.centerIn: parent; modal: true; focus: true; padding: 24
            background: Rectangle { radius: 22; color: page.theme.card; border.color: page.theme.line }
            contentItem: ColumnLayout {
                spacing: 16
                Keys.onReturnPressed: removeButton.clicked()
                Keys.onEnterPressed: removeButton.clicked()
                Label { text: page.card ? qsTr("删除「%1」？复习进度会一起删除。").arg(page.card.word) : ""; color: page.theme.text; textFormat: Text.PlainText }
                RowLayout {
                    Layout.alignment: Qt.AlignRight; spacing: 8
                    DesignButton { theme: page.theme; text: qsTr("取消  Esc"); onClicked: confirmRemove.close() }
                    DesignButton { id: removeButton; theme: page.theme; primary: true; text: qsTr("删除  Enter"); onClicked: { page.commitMeaning(); page.workspace.removeWord(page.selectedId); confirmRemove.close(); page.nextDue() } }
                }
            }
            onOpened: contentItem.forceActiveFocus()
        }
        Popup {
            id: limits
            objectName: "wordLimits"
            parent: Overlay.overlay; anchors.centerIn: parent; modal: true; focus: true; padding: 24
            background: Rectangle { radius: 22; color: page.theme.card; border.color: page.theme.line }
            contentItem: GridLayout {
                columns: 2; columnSpacing: 16; rowSpacing: 12
                Label { Layout.columnSpan: 2; text: qsTr("每日上限"); font.pixelSize: 17; font.weight: Font.DemiBold; color: page.theme.text }
                Label { text: qsTr("新词"); color: page.theme.text }
                SpinBox { objectName: "newPerDay"; from: 0; to: 9999; editable: true; value: page.workspace.newPerDay; onValueModified: page.workspace.newPerDay = value }
                Label { text: qsTr("复习"); color: page.theme.text }
                SpinBox { objectName: "reviewsPerDay"; from: 0; to: 9999; editable: true; value: page.workspace.reviewsPerDay; onValueModified: page.workspace.reviewsPerDay = value }
                Label {
                    Layout.columnSpan: 2; Layout.maximumWidth: 320
                    text: qsTr("学习中的词（刚加入或刚忘记、几分钟后再看）不受上限限制。每天凌晨 4 点开始新的一天。")
                    color: page.theme.muted; font.pixelSize: 12; wrapMode: Text.Wrap
                }
                DesignButton { Layout.columnSpan: 2; Layout.alignment: Qt.AlignRight; theme: page.theme; primary: true; text: qsTr("完成"); onClicked: limits.close() }
            }
        }
        FileDialog {
            id: exportDialog
            property string format: "csv"
            property string status: ""
            title: format === "anki" ? qsTr("导出为 Anki 可导入的 TSV") : qsTr("导出为 CSV")
            fileMode: FileDialog.SaveFile
            nameFilters: format === "anki" ? [qsTr("Anki 文本 (*.txt *.tsv)")] : [qsTr("CSV 文件 (*.csv)")]
            defaultSuffix: format === "anki" ? "txt" : "csv"
            onAccepted: {
                const error = page.workspace.exportWords(selectedFile, format)
                status = error.length ? error : qsTr("已导出 %1 个生词。").arg(page.workspace.words.length)
            }
        }
    }
}
