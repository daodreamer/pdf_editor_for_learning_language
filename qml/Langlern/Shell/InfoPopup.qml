pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

// Product information: "about" (name, version, developer, licence) and "help" (quick start).
Popup {
    id: info
    objectName: "infoPopup"
    required property Theme theme
    property string page: "about"
    signal shortcutsRequested()
    function show(which: string): void { page = which; open() }

    readonly property bool mac: Qt.platform.os === "osx"
    readonly property string version: Qt.application.version.length > 0 ? Qt.application.version : "1.0.0"
    parent: Overlay.overlay; anchors.centerIn: parent
    modal: true; padding: 26; width: Math.min(440, parent ? parent.width - 32 : 440)
    height: Math.min(infoContent.implicitHeight + 52, parent ? parent.height - 32 : 720)
    background: Rectangle {
        readonly property bool blocksInkInput: true
        radius: 26; color: info.theme.card; border.color: info.theme.line
        Rectangle { z: -1; anchors.fill: parent; anchors.topMargin: 4; anchors.bottomMargin: -4; radius: parent.radius; color: info.theme.shadow }
    }
    component InfoRow: RowLayout {
        id: row
        property string label
        property string value
        Layout.fillWidth: true; spacing: 12
        Label { text: row.label; color: info.theme.muted; Layout.preferredWidth: 72 }
        Label { text: row.value; color: info.theme.text; Layout.fillWidth: true; wrapMode: Text.Wrap; textFormat: Text.PlainText }
    }
    component Step: ColumnLayout {
        id: step
        property string title
        property string body
        Layout.fillWidth: true; spacing: 2
        Label { text: step.title; font.weight: Font.DemiBold; color: info.theme.text; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Label { text: step.body; color: info.theme.muted; font.pixelSize: 13; Layout.fillWidth: true; wrapMode: Text.Wrap; lineHeight: 1.3 }
    }
    contentItem: ScrollView {
        id: infoScroll
        clip: true
        contentWidth: availableWidth
        ColumnLayout {
            id: infoContent
            width: infoScroll.availableWidth
            spacing: 14

            // About
            ColumnLayout {
                visible: info.page === "about"
                Layout.fillWidth: true; spacing: 14
                RowLayout {
                    spacing: 14
                    Image {
                        source: "qrc:/about/icons/linguapdf-128.png"
                        sourceSize: Qt.size(128, 128); mipmap: true
                        Layout.preferredWidth: 56; Layout.preferredHeight: 56
                    }
                    ColumnLayout {
                        spacing: 2
                        Label { text: "LinguaPDF"; font.pixelSize: 22; font.weight: Font.Bold; color: info.theme.text }
                        Label { objectName: "aboutVersion"; text: qsTr("版本 %1").arg(info.version); color: info.theme.muted }
                    }
                }
                Label {
                    Layout.fillWidth: true; wrapMode: Text.Wrap; color: info.theme.text
                    text: qsTr("面向语言学习者的离线 PDF 阅读与练习工具：在扫描教材上直接填写答案、手写标记、查词朗读和复习生词。")
                }
                ColumnLayout {
                    Layout.fillWidth: true; spacing: 8
                    InfoRow { label: qsTr("开发者"); value: "DaoDreamer Studio" }
                    InfoRow { label: qsTr("版本"); value: info.version }
                    InfoRow { label: qsTr("许可证"); value: qsTr("MIT 开源许可证") }
                    InfoRow { label: qsTr("技术"); value: "Qt 6 · PDFium" }
                }
                Label {
                    Layout.fillWidth: true; wrapMode: Text.Wrap; color: info.theme.muted; font.pixelSize: 12
                    text: qsTr("所有功能均在本机离线运行，练习数据只保存在这台电脑上。第三方组件的许可证见随附的 THIRD-PARTY-NOTICES 文件。")
                }
                Label { text: "© 2026 DaoDreamer Studio"; color: info.theme.muted; font.pixelSize: 12 }
            }

            // Help
            ColumnLayout {
                visible: info.page === "help"
                Layout.fillWidth: true; spacing: 12
                Label { text: qsTr("帮助"); font.pixelSize: 20; font.weight: Font.Bold; color: info.theme.text }
                Step { title: qsTr("1. 导入练习册"); body: qsTr("点击“导入练习册”或把 PDF 拖进窗口。原文件只读，不会被修改。") }
                Step { title: qsTr("2. 填写答案"); body: qsTr("在页面空白处单击即可输入；拖动可选择原文文字并复制。") }
                Step { title: qsTr("3. 手写与擦除"); body: qsTr("切换到画笔直接书写，可选颜色和粗细；橡皮擦按整笔擦除。") }
                Step { title: qsTr("4. 查词、朗读与生词本"); body: qsTr("选中原文后可查词、朗读或加入生词本，在“生词本”中按计划复习。") }
                Step { title: qsTr("5. 保存与导出"); body: qsTr("练习进度自动保存在本机。需要分享或打印时，用“导出新 PDF”生成一份新文件。") }
                Label {
                    Layout.fillWidth: true; wrapMode: Text.Wrap; color: info.theme.muted; font.pixelSize: 12
                    text: info.mac ? qsTr("按 ⌘? 随时查看全部快捷键。") : qsTr("按 F1 随时查看全部快捷键。")
                }
            }

            RowLayout {
                Layout.fillWidth: true; spacing: 10
                Item { Layout.fillWidth: true }
                DesignButton {
                    visible: info.page === "help"
                    objectName: "helpShortcuts"; theme: info.theme; text: qsTr("全部快捷键")
                    onClicked: { info.close(); info.shortcutsRequested() }
                }
                DesignButton { objectName: "infoClose"; theme: info.theme; text: qsTr("完成"); primary: true; onClicked: info.close() }
            }
        }
    }
}
