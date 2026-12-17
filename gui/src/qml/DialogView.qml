import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Controls.Material

Item {
    id: dialog
    property alias header: headerLabel.text
    property alias title: titleLabel.text
    property alias buttonText: okButton.text
    property alias buttonEnabled: okButton.enabled
    property alias buttonVisible: okButton.visible
    property Item restoreFocusItem
    default property Item mainItem: null

    signal accepted()
    signal rejected()

    function close() {
        root.closeDialog();
    }

    Keys.onEscapePressed: close()

    Keys.onMenuPressed: {
        if (okButton.enabled)
            okButton.clicked()
    }

    StackView.onDeactivating: {
        restoreFocusItem = Window.window.activeFocusItem;
    }

    StackView.onActivated: {
        if (!restoreFocusItem) {
            let item = mainItem.nextItemInFocusChain();
            if (item)
                item.forceActiveFocus(Qt.TabFocusReason);
        } else {
            restoreFocusItem.forceActiveFocus(Qt.TabFocusReason);
            restoreFocusItem = null;
        }
    }

    onMainItemChanged: {
        if (mainItem) {
            mainItem.parent = contentItem;
            mainItem.anchors.fill = contentItem;
        }
    }

    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0; color: "#211a2b" }
            GradientStop { position: 1; color: "#17141f" }
        }
    }

    ToolBar {
        id: toolBar
        background: Rectangle {
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0; color: "#34233f" }
                GradientStop { position: 1; color: "#211a2b" }
            }
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 2
                color: "#8745ad"
            }
        }
        anchors {
            top: parent.top
            left: parent.left
            right: parent.right
        }
        height: 78

        RowLayout {
            anchors {
                fill: parent
                leftMargin: 10
                rightMargin: 10
            }

            Button {
                id: backButton
                Layout.alignment: Qt.AlignVCenter
                Layout.preferredWidth: 96
                Layout.preferredHeight: 40
                text: qsTr("‹ Back")
                font.pixelSize: 15
                focusPolicy: Qt.NoFocus
                background: Rectangle {
                    radius: 9
                    color: backButton.down ? "#57346c" : backButton.hovered ? "#40314d" : "#302a3a"
                    border.color: backButton.hovered ? "#a16ac1" : "#493d55"
                }
                onClicked: {
                    dialog.rejected();
                    dialog.close();
                }
            }

            Item { Layout.fillWidth: true }

            Button {
                id: okButton
                Layout.alignment: Qt.AlignVCenter
                Layout.preferredHeight: 40
                leftPadding: 14
                rightPadding: 14
                font.pixelSize: 14
                font.bold: true
                focusPolicy: Qt.NoFocus
                background: Rectangle {
                    radius: 9
                    color: okButton.enabled ? (okButton.down ? "#673687" : "#79499b") : "#493b53"
                    border.color: okButton.enabled ? "#ae79cb" : "#5a4b63"
                }
                onClicked: dialog.accepted()
            }
        }

        Label {
            id: titleLabel
            anchors.centerIn: parent
            width: Math.max(0, parent.width - 320)
            horizontalAlignment: Qt.AlignHCenter
            verticalAlignment: Qt.AlignVCenter
            font.bold: true
            font.pixelSize: 22
            color: "#f6edff"
            elide: Text.ElideRight
        }

        Label {
            id: headerLabel
            anchors {
                top: titleLabel.bottom
                horizontalCenter: parent.horizontalCenter
            }
            width: Math.max(0, parent.width - 320)
            horizontalAlignment: Qt.AlignHCenter
            verticalAlignment: Qt.AlignVCenter
            font.pixelSize: 11
            color: "#cbb5dd"
            elide: Text.ElideRight
        }
    }

    Rectangle {
        anchors {
            top: toolBar.bottom
            left: parent.left
            right: parent.right
            bottom: parent.bottom
            margins: 12
        }
        radius: 12
        color: "#211d2b"
        border.color: "#493955"
    }

    Item {
        id: contentItem
        anchors {
            top: toolBar.bottom
            left: parent.left
            right: parent.right
            bottom: parent.bottom
            margins: 12
        }
    }
}
