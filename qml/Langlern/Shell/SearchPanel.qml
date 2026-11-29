pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Find bar with its result list, floating over the top right of the page area. Searches the
// PDF text layer and the stored whole-book OCR; Enter / Shift+Enter step through the hits,
// Esc closes (highlights go with it). The query stays for the next ⌘F / Ctrl+F.
Rectangle {
    id: panel
    objectName: "searchPanel"
    required property Theme theme
    required property ShellState shell
    readonly property DocumentSearch search: shell.search
    readonly property bool mac: Qt.platform.os === "osx"
    signal closed()
    // Keeps ink and text input away from the panel area (see ReaderPane input routing).
    readonly property bool blocksInkInput: true
    visible: search.open
    width: Math.min(380, parent ? parent.width - 24 : 380)
    height: column.implicitHeight + 20
    radius: 18
    color: theme.card
    border.color: theme.line

    function openAndFocus(): void {
        search.open = true
        field.forceActiveFocus()
        field.selectAll()
    }
    function close(): void {
        search.open = false
        closed()
    }
    function escaped(text: string): string {
        return text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
    }

    // Swallow clicks and wheel so they never reach the page underneath.
    MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; onWheel: function(wheel) { wheel.accepted = true } }

    ColumnLayout {
        id: column
        anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
        anchors.margins: 10
        spacing: 8
        RowLayout {
            Layout.fillWidth: true; spacing: 4
            LineIcon { symbol: "search"; ink: panel.theme.muted; size: 18; Layout.leftMargin: 4 }
            TextField {
                id: field
                objectName: "searchField"
                Layout.fillWidth: true
                placeholderText: qsTr("搜索全书（原文与识别文字）")
                text: panel.search.query
                onTextEdited: panel.search.query = text
                selectByMouse: true
                font.pixelSize: 14
                color: panel.theme.text
                placeholderTextColor: panel.theme.faint
                background: Rectangle { radius: 10; color: panel.theme.fill; border.width: field.activeFocus ? 1.5 : 0; border.color: panel.theme.accent }
                Keys.onReturnPressed: function(event) { if (event.modifiers & Qt.ShiftModifier) panel.search.previous(); else panel.search.next() }
                Keys.onEnterPressed: function(event) { if (event.modifiers & Qt.ShiftModifier) panel.search.previous(); else panel.search.next() }
                Keys.onEscapePressed: panel.close()
                Accessible.name: qsTr("搜索全书")
            }
            DesignButton {
                objectName: "searchPrevious"; theme: panel.theme; text: qsTr("上一处"); symbol: "previous"; iconOnly: true
                enabled: panel.search.count > 0; onClicked: panel.search.previous()
                Accessible.name: panel.mac ? qsTr("上一处（⇧↩ / ⇧⌘G）") : qsTr("上一处（Shift+Enter / Shift+F3）")
            }
            DesignButton {
                objectName: "searchNext"; theme: panel.theme; text: qsTr("下一处"); symbol: "next"; iconOnly: true
                enabled: panel.search.count > 0; onClicked: panel.search.next()
                Accessible.name: panel.mac ? qsTr("下一处（↩ / ⌘G）") : qsTr("下一处（Enter / F3）")
            }
            DesignButton {
                objectName: "searchClose"; theme: panel.theme; text: qsTr("关闭搜索"); symbol: "close"; iconOnly: true
                onClicked: panel.close()
                Accessible.name: qsTr("关闭搜索（Esc）")
            }
        }
        RowLayout {
            Layout.fillWidth: true; spacing: 8
            Label {
                objectName: "searchStatus"
                Layout.fillWidth: true
                text: panel.search.status
                color: panel.theme.muted; font.pixelSize: 12; elide: Text.ElideRight
            }
            CheckBox {
                id: accents
                objectName: "searchAccents"
                text: qsTr("区分重音")
                checked: panel.search.accentSensitive
                onToggled: panel.search.accentSensitive = checked
                font.pixelSize: 12
                padding: 0
                focusPolicy: Qt.TabFocus
                contentItem: Text { leftPadding: accents.indicator.width + 6; text: accents.text; font: accents.font; color: panel.theme.text; verticalAlignment: Text.AlignVCenter }
                indicator: Rectangle {
                    implicitWidth: 16; implicitHeight: 16; radius: 4
                    y: (accents.height - height) / 2
                    color: accents.checked ? panel.theme.accent : panel.theme.fill
                    border.color: accents.checked ? panel.theme.accent : panel.theme.line
                    Text { anchors.centerIn: parent; visible: accents.checked; text: "✓"; color: panel.theme.accentInk; font.pixelSize: 11 }
                }
                Accessible.name: qsTr("区分重音（关闭时 eleve 也能找到 élève）")
            }
        }
        Label {
            objectName: "searchNote"
            visible: text.length > 0
            Layout.fillWidth: true
            text: panel.search.note
            wrapMode: Text.Wrap
            color: panel.theme.muted; font.pixelSize: 11
        }
        ListView {
            id: results
            objectName: "searchResults"
            visible: panel.search.count > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, Math.max(120, (panel.parent ? panel.parent.height * 0.6 : 400)))
            clip: true
            model: panel.search
            currentIndex: panel.search.currentIndex
            onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
            boundsBehavior: Flickable.StopAtBounds
            reuseItems: true
            ScrollBar.vertical: ScrollBar {}
            delegate: ItemDelegate {
                id: row
                required property int index
                required property int page
                required property string before
                required property string match
                required property string after
                required property bool current
                width: results.width
                padding: 8
                focusPolicy: Qt.NoFocus
                background: Rectangle { radius: 10; color: row.current ? panel.theme.tint : row.hovered ? panel.theme.fill : "transparent" }
                contentItem: RowLayout {
                    spacing: 10
                    Label {
                        Layout.alignment: Qt.AlignTop
                        Layout.preferredWidth: 46
                        text: qsTr("第 %1 页").arg(row.page)
                        color: row.current ? panel.theme.accentText : panel.theme.muted; font.pixelSize: 11
                    }
                    Text {
                        Layout.fillWidth: true
                        textFormat: Text.StyledText
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                        font.pixelSize: 12
                        color: panel.theme.text
                        text: panel.escaped(row.before) + "<b>" + panel.escaped(row.match) + "</b>" + panel.escaped(row.after)
                    }
                }
                onClicked: panel.search.activate(row.index)
                Accessible.name: qsTr("第 %1 页：%2").arg(row.page).arg(row.before + row.match + row.after)
            }
        }
    }
}
