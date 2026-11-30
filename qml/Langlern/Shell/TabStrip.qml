pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic

// Tabs of one window. Click to switch, middle-click or × to close, drag to reorder; a tab pulled
// away from the strip (or out of the window) becomes its own window or joins the LinguaPDF
// window it is dropped on (AppHub.dropTab).
Rectangle {
    id: strip
    objectName: "tabStrip"
    required property DocumentTabs tabs
    required property Theme theme
    // Other LinguaPDF windows are open: even a window's only tab can be dragged into one of them.
    property bool otherWindows: false
    signal closeRequested(int index)
    // While a tab is dragged away from the strip (screen coordinates), and when the drag ends.
    signal dragMoved(point global)
    signal dragEnded()
    signal newTabRequested()
    // index: the dragged tab; global: release point in screen coordinates.
    signal detachRequested(int index, point global)
    // A tab released this far above or below the strip leaves it.
    readonly property real detachDistance: 48
    implicitHeight: 40
    color: tabs.dropHover ? theme.tint : theme.canvas
    // A tab dragged from another window is over this one: releasing merges it here.
    Rectangle {
        objectName: "tabDropHint"
        visible: strip.tabs.dropHover
        anchors.fill: parent
        color: "transparent"; border.color: strip.theme.accent; border.width: 2; radius: 10
        Text {
            anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
            text: qsTr("松开以并入此窗口"); font.pixelSize: 12; color: strip.theme.accentText
        }
    }

    ListView {
        id: list
        objectName: "tabList"
        anchors { left: parent.left; top: parent.top; bottom: parent.bottom; leftMargin: 8; topMargin: 4 }
        width: Math.min(contentWidth, strip.width - addButton.width - 24)
        orientation: ListView.Horizontal
        interactive: false
        clip: true
        spacing: 2
        model: strip.tabs
        readonly property real tabWidth: Math.max(96, Math.min(220, (strip.width - addButton.width - 24) / Math.max(1, count) - spacing))
        delegate: AbstractButton {
            id: tab
            required property int index
            required property string title
            required property bool loading
            readonly property bool current: index === strip.tabs.currentIndex
            property bool detaching: false
            objectName: "tab" + index
            width: list.tabWidth; height: list.height
            hoverEnabled: true
            text: title.length > 0 ? title : qsTr("书架")
            opacity: detaching ? 0.45 : 1
            Accessible.name: text
            contentItem: Item {
                Text {
                    anchors { left: parent.left; right: closeButton.left; verticalCenter: parent.verticalCenter; leftMargin: 14; rightMargin: 4 }
                    text: tab.text; elide: Text.ElideMiddle
                    font.pixelSize: 13; font.weight: tab.current ? Font.DemiBold : Font.Normal
                    color: tab.current ? strip.theme.text : strip.theme.muted
                }
                AbstractButton {
                    id: closeButton
                    objectName: "tabClose"
                    anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                    width: 22; height: 22
                    visible: tab.current || tab.hovered
                    onClicked: strip.closeRequested(tab.index)
                    Accessible.name: qsTr("关闭标签页")
                    contentItem: LineIcon { symbol: "close"; size: 14; ink: strip.theme.muted; anchors.centerIn: parent }
                    background: Rectangle { radius: 11; color: closeButton.hovered ? strip.theme.fill : "transparent" }
                }
            }
            background: Rectangle {
                radius: 10
                color: tab.current ? strip.theme.surface : tab.hovered ? strip.theme.fill : "transparent"
                Rectangle { // bottom corners square: the front tab joins the page below
                    visible: tab.current
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                    height: parent.radius; color: parent.color
                }
            }
            onClicked: strip.tabs.currentIndex = index
            // Drag: reorder within the strip; far enough away it detaches on release.
            MouseArea {
                id: drag
                anchors.fill: parent
                anchors.rightMargin: closeButton.visible ? 34 : 0
                acceptedButtons: Qt.LeftButton | Qt.MiddleButton
                property real pressX: 0
                property bool moved: false
                onPressed: function(mouse) {
                    pressX = mouse.x; moved = false
                    if (mouse.button === Qt.LeftButton) strip.tabs.currentIndex = tab.index
                }
                onPositionChanged: function(mouse) {
                    if (!(mouse.buttons & Qt.LeftButton)) return
                    if (!moved && Math.abs(mouse.x - pressX) < 6 && Math.abs(mouse.y - tab.height / 2) < 12) return
                    moved = true
                    const inStrip = mapToItem(strip, mouse.x, mouse.y)
                    const window = tab.Window.window
                    const inWindow = mapToItem(null, mouse.x, mouse.y)
                    const outside = !window || inWindow.x < 0 || inWindow.y < 0 || inWindow.x > window.width || inWindow.y > window.height
                    tab.detaching = (strip.tabs.count > 1 || strip.otherWindows)
                        && (outside || inStrip.y < -strip.detachDistance || inStrip.y > strip.height + strip.detachDistance)
                    if (tab.detaching) { strip.dragMoved(mapToGlobal(mouse.x, mouse.y)); return }
                    strip.dragEnded()
                    const inList = mapToItem(list.contentItem, mouse.x, mouse.y)
                    const target = Math.max(0, Math.min(strip.tabs.count - 1, Math.floor(inList.x / (list.tabWidth + list.spacing))))
                    if (target !== tab.index) strip.tabs.move(tab.index, target)
                }
                onReleased: function(mouse) {
                    if (mouse.button === Qt.MiddleButton) { if (containsMouse) strip.closeRequested(tab.index); return }
                    const global = mapToGlobal(mouse.x, mouse.y)
                    const inWindow = mapToItem(null, mouse.x, mouse.y)
                    const window = tab.Window.window
                    const outside = !window || inWindow.x < 0 || inWindow.y < 0 || inWindow.x > window.width || inWindow.y > window.height
                    const detach = moved && (tab.detaching || outside)
                    tab.detaching = false
                    strip.dragEnded()
                    if (detach) strip.detachRequested(tab.index, global)
                }
                onCanceled: { tab.detaching = false; strip.dragEnded() }
            }
        }
    }
    AbstractButton {
        id: addButton
        objectName: "newTabButton"
        anchors { left: list.right; leftMargin: 6; verticalCenter: list.verticalCenter }
        width: 28; height: 28
        hoverEnabled: true
        onClicked: strip.newTabRequested()
        Accessible.name: qsTr("新建标签页")
        contentItem: LineIcon { symbol: "plus"; size: 16; ink: strip.theme.muted; anchors.centerIn: parent }
        background: Rectangle { radius: 14; color: addButton.hovered ? strip.theme.fill : "transparent" }
        Loader {
            active: addButton.hovered
            sourceComponent: HoverTip { parent: addButton; theme: strip.theme; visible: true; text: qsTr("新建标签页") + (Qt.platform.os === "osx" ? "  ⌘T" : "  Ctrl+T") }
        }
    }
}
