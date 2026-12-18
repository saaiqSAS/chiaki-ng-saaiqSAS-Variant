import QtQuick
import QtQuick.Layouts
import QtQml.Models
import QtQuick.Controls
import QtQuick.Controls.Material

import org.streetpea.chiaking

Pane {
    padding: 0
    id: consolePane
    StackView.onActivated: {
        forceActiveFocus(Qt.TabFocusReason);
        if(!Chiaki.autoConnect && !root.initialAsk && !Chiaki.window.directStream)
        {
            root.initialAsk = true;
            if(Chiaki.settings.addSteamShortcutAsk && (typeof Chiaki.createSteamShortcut === "function"))
                root.showRemindDialog(qsTr("Official Steam artwork + controller layout"), qsTr("Would you like to either create a new non-Steam game for chiaki-ng\nor update an existing non-Steam game with the official artwork and controller layout?") + "\n\n" + qsTr("(Note: If you select no now and want to do this later, click the button or press R3 from the main menu.)"), false, () => root.showSteamShortcutDialog(true));
            else if(Chiaki.settings.remotePlayAsk)
            {
                if(!Chiaki.settings.psnRefreshToken || !Chiaki.settings.psnAuthToken || !Chiaki.settings.psnAuthTokenExpiry || !Chiaki.settings.psnAccountId)
                    root.showRemindDialog(qsTr("Remote Play via PSN"), qsTr("Would you like to connect to PSN?\nThis enables:\n- Automatic registration\n- Playing outside of your home network without port forwarding?") + "\n\n" + qsTr("(Note: If you select no now and want to do this later, go to the Config section of the settings.)"), true, () => root.showPSNTokenDialog(false));
                else
                    Chiaki.settings.remotePlayAsk = false;
            }
        }
    }
    Keys.onUpPressed: hostsView.selectNextHost(-1)
    Keys.onDownPressed: hostsView.selectNextHost(1)
    Keys.onMenuPressed: settingsButton.clicked()
    Keys.onReturnPressed: {
        if (root.streamInBackground)
            root.resumeGameplay();
        else if (hostsView.currentItem)
            hostsView.currentItem.connectToHost();
    }
    Keys.onYesPressed: if (hostsView.currentItem) hostsView.currentItem.wakeUpHost()
    Keys.onNoPressed: if (hostsView.currentItem) hostsView.currentItem.deleteHost()
    Keys.onEscapePressed: {
        if (Chiaki.session)
            Chiaki.window.close();
        else
            root.showConfirmDialog(qsTr("Quit"), qsTr("Are you sure you want to quit?"), () => Qt.quit());
    }
    Keys.onPressed: (event) => {
        if (event.modifiers)
            return;
        switch (event.key) {
        case Qt.Key_PageUp:
            if (hostsView.currentItem) hostsView.currentItem.setConsolePin();
            event.accepted = true;
            break;
        case Qt.Key_PageDown:
            if (Chiaki.settings.psnAuthToken) Chiaki.refreshPsnToken();
            event.accepted = true;
            break;
        case Qt.Key_F1:
            if (typeof Chiaki.createSteamShortcut === "function") root.showSteamShortcutDialog(false);
            event.accepted = true;
            break;
        case Qt.Key_F2:
            root.showManualHostDialog();
            event.accepted = true;
            break;
        }
    }

    component TopBarAction: Button {
        id: action
        property url hintSource: ""
        property string helpText: ""
        Layout.alignment: Qt.AlignVCenter
        Layout.preferredHeight: 40
        font.pixelSize: 14
        font.weight: Font.DemiBold
        focusPolicy: Qt.NoFocus
        hoverEnabled: true
        leftPadding: hintSource.toString().length ? 34 : 12
        rightPadding: 12
        background: Rectangle {
            radius: 9
            color: action.down ? "#57346c" : action.hovered ? "#40314d" : "#302a3a"
            border.color: action.hovered ? "#a16ac1" : "#493d55"
        }
        Image {
            anchors.left: parent.left
            anchors.leftMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            width: 20
            height: 20
            source: action.hintSource
            sourceSize: Qt.size(width, height)
            visible: action.hintSource.toString().length > 0
        }
        ToolTip.visible: hovered && helpText.length > 0
        ToolTip.delay: 700
        ToolTip.text: helpText
    }

    ToolBar {
        id: toolBar
        readonly property bool compact: width < 850
        readonly property bool hasSteam: typeof Chiaki.createSteamShortcut === "function"
        readonly property bool hasPsn: !!Chiaki.settings.psnAuthToken
        anchors {
            top: parent.top
            left: parent.left
            right: parent.right
        }
        height: 68
        padding: 0
        background: Rectangle {
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0; color: "#292035" }
                GradientStop { position: 1; color: "#1b1823" }
            }
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 2
                color: "#8745ad"
            }
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 14
            anchors.rightMargin: 16
            spacing: 8

            TopBarAction {
                visible: toolBar.width >= 460
                Layout.preferredWidth: 40
                text: "×"
                font.pixelSize: 23
                helpText: qsTr("Quit Chiaki")
                Accessible.name: qsTr("Quit Chiaki")
                onClicked: Chiaki.session ? Chiaki.window.close() : Qt.quit()
            }

            Rectangle {
                visible: toolBar.width >= 460
                Layout.preferredWidth: 1
                Layout.preferredHeight: 28
                Layout.alignment: Qt.AlignVCenter
                color: "#51445e"
            }

            TopBarAction {
                text: toolBar.width < 510 ? "+" : qsTr("Add manual host")
                hintSource: toolBar.compact ? "" : "qrc:/icons/r3.svg"
                helpText: qsTr("Add manual host (F2)")
                Accessible.name: qsTr("Add manual host")
                onClicked: root.showManualHostDialog()
            }

            TopBarAction {
                visible: toolBar.hasSteam && !toolBar.compact
                text: qsTr("Steam shortcut")
                hintSource: "qrc:/icons/l3.svg"
                helpText: qsTr("Create Steam shortcut (F1)")
                onClicked: root.showSteamShortcutDialog(false)
            }

            TopBarAction {
                visible: toolBar.hasPsn && !toolBar.compact
                text: qsTr("Refresh PSN hosts")
                hintSource: "qrc:/icons/r1.svg"
                helpText: qsTr("Refresh PSN hosts (Page Down)")
                onClicked: Chiaki.refreshPsnToken()
            }

            TopBarAction {
                id: moreButton
                visible: toolBar.compact && (toolBar.hasSteam || toolBar.hasPsn || toolBar.width < 460)
                Layout.preferredWidth: 40
                text: "⋯"
                font.pixelSize: 21
                helpText: qsTr("More actions")
                Accessible.name: qsTr("More actions")
                onClicked: moreMenu.open()
                Menu {
                    id: moreMenu
                    y: moreButton.height + 4
                    x: moreButton.width - width
                    MenuItem {
                        text: qsTr("Create Steam shortcut")
                        visible: toolBar.hasSteam
                        onTriggered: root.showSteamShortcutDialog(false)
                    }
                    MenuItem {
                        text: qsTr("Refresh PSN hosts")
                        visible: toolBar.hasPsn
                        onTriggered: Chiaki.refreshPsnToken()
                    }
                    MenuItem {
                        text: qsTr("Quit Chiaki")
                        visible: toolBar.width < 460
                        onTriggered: Chiaki.session ? Chiaki.window.close() : Qt.quit()
                    }
                }
            }

            Item { Layout.fillWidth: true }

            TopBarAction {
                id: settingsButton
                Layout.preferredWidth: 40
                leftPadding: 8
                rightPadding: 8
                icon.source: "qrc:/icons/settings-20px.svg"
                icon.width: 24
                icon.height: 24
                helpText: qsTr("Settings")
                Accessible.name: qsTr("Settings")
                onClicked: root.showSettingsDialog()
            }

            Rectangle {
                Layout.preferredWidth: 1
                Layout.preferredHeight: 28
                Layout.alignment: Qt.AlignVCenter
                color: "#51445e"
            }

            RowLayout {
                id: brandWordmark
                Layout.alignment: Qt.AlignVCenter
                spacing: 5
                Accessible.name: "saaiqSAS Variant"
                Label {
                    text: "saaiqSAS"
                    font.pixelSize: toolBar.width < 510 ? 16 : 21
                    font.bold: true
                    color: "#f6edff"
                }
                Rectangle {
                    Layout.preferredWidth: variantLabel.implicitWidth + 12
                    Layout.preferredHeight: 23
                    radius: 6
                    color: "#462d58"
                    border.color: "#705087"
                    Label {
                        id: variantLabel
                        anchors.centerIn: parent
                        text: "Variant"
                        font.pixelSize: toolBar.width < 510 ? 10 : 12
                        font.bold: true
                        color: "#e2c6f7"
                    }
                }
            }
        }
    }

    readonly property int visibleHostCount: {
        const hosts = Chiaki.hosts || []
        let count = 0
        for (let i = 0; i < hosts.length; ++i)
            if (hosts[i].display) ++count
        return count
    }

    component HostActionButton: Button {
        id: actionButton
        property string controllerIcon: ""
        property bool showControllerIcon: false
        Layout.preferredWidth: 142
        Layout.preferredHeight: 32
        flat: true
        padding: 4
        leftPadding: showControllerIcon ? 30 : 8
        rightPadding: 8
        font.pixelSize: 13
        focusPolicy: Qt.NoFocus
        Material.roundedScale: Material.SmallScale
        background: Rectangle {
            radius: 7
            color: actionButton.down ? "#503562" : actionButton.hovered ? "#40334b" : "#30323f"
            border.color: actionButton.hovered ? "#9862b9" : "#414353"
        }
        Image {
            anchors.left: parent.left
            anchors.leftMargin: 7
            anchors.verticalCenter: parent.verticalCenter
            width: 20
            height: 20
            source: parent.controllerIcon
            visible: parent.showControllerIcon
            sourceSize: Qt.size(width, height)
        }
    }

    Rectangle {
        id: activeStreamBar
        anchors {
            top: toolBar.bottom
            left: parent.left
            right: parent.right
            topMargin: visible ? 8 : 0
            leftMargin: 18
            rightMargin: 24
        }
        visible: root.streamInBackground || !!Chiaki.session?.browserOnly
        height: visible ? activeStreamLayout.implicitHeight + 12 : 0
        radius: 9
        color: "#352645"
        border.color: "#765096"

        RowLayout {
            id: activeStreamLayout
            anchors.fill: parent
            anchors.margins: 6
            Label {
                Layout.fillWidth: true
                Layout.leftMargin: 6
                text: {
                    if (!Chiaki.session?.browserOnly)
                        return qsTr("Remote Play is active");
                    if (!Chiaki.session.connected)
                        return qsTr("Connecting to PlayStation…");
                    return Chiaki.lanShareUrl.length > 0
                        ? qsTr("PlayStation connected. Open the browser link below to play.")
                        : qsTr("PlayStation connected. The browser server is unavailable.");
                }
                color: "#f6edff"
                wrapMode: Text.WordWrap
            }
            Button {
                text: Chiaki.session?.browserOnly ? qsTr("Disconnect") : qsTr("Resume gameplay")
                onClicked: Chiaki.session?.browserOnly ? root.disconnectRelay() : root.resumeGameplay()
            }
        }
    }

    RowLayout {
        id: listHeading
        anchors {
            top: activeStreamBar.bottom
            left: parent.left
            right: parent.right
            leftMargin: 18
            rightMargin: 24
        }
        height: 48
        spacing: 10

        Label {
            text: qsTr("Your consoles")
            font.pixelSize: 22
            font.bold: true
            color: "#f1edf8"
        }
        Rectangle {
            Layout.alignment: Qt.AlignVCenter
            Layout.preferredWidth: versionText.implicitWidth + 18
            Layout.preferredHeight: 24
            radius: 7
            color: "#3c2a50"
            border.color: "#755293"
            Label {
                id: versionText
                anchors.centerIn: parent
                text: "v" + Qt.application.version
                font.pixelSize: 12
                font.bold: true
                color: "#e9d2fa"
            }
        }
        Label {
            visible: consolePane.width >= 560
            text: consolePane.visibleHostCount === 1 ? qsTr("1 console") : qsTr("%1 consoles").arg(consolePane.visibleHostCount)
            font.pixelSize: 13
            color: "#b5afc4"
        }
        Item { Layout.fillWidth: true }

        Button {
            id: profileButton
            Layout.maximumWidth: Math.min(260, Math.max(96, consolePane.width * 0.42))
            text: (consolePane.width < 560 ? "" : qsTr("Profile: "))
                + (Chiaki.settings.currentProfile || qsTr("Default")) + " ▾"
            enabled: !Chiaki.session
            Accessible.name: qsTr("Switch profile, current profile: %1").arg(Chiaki.settings.currentProfile || qsTr("Default"))
            onClicked: profileMenu.open()
            contentItem: Label {
                text: profileButton.text
                font.pixelSize: 14
                font.bold: true
                color: "#f1edf8"
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
            background: Rectangle {
                radius: 8
                color: profileButton.down ? "#503562" : profileButton.hovered ? "#40334b" : "#30323f"
                border.color: profileButton.hovered ? "#9862b9" : "#414353"
            }

            Menu {
                id: profileMenu
                y: profileButton.height + 4
                x: profileButton.width - width
                width: Math.max(190, profileButton.width)

                ButtonGroup { id: profileGroup }
                Instantiator {
                    model: (Chiaki.settings.profiles || []).filter(function(name) { return name !== "create new profile" })
                    delegate: MenuItem {
                        property string profileName: modelData
                        text: profileName === "default" ? qsTr("Default") : profileName
                        checkable: true
                        ButtonGroup.group: profileGroup
                        checked: profileName === "default" ? !Chiaki.settings.currentProfile : Chiaki.settings.currentProfile === profileName
                        onTriggered: {
                            const next = profileName === "default" ? "" : profileName
                            if (Chiaki.settings.currentProfile !== next)
                                Chiaki.settings.currentProfile = next
                        }
                    }
                    onObjectAdded: (index, object) => profileMenu.insertItem(index, object)
                    onObjectRemoved: (index, object) => profileMenu.removeItem(object)
                }
                MenuSeparator { }
                MenuItem {
                    text: qsTr("Manage profiles…")
                    onTriggered: root.showProfileDialog()
                }
            }
        }
    }

    ListView {
        id: hostsView
        keyNavigationWraps: true
        keyNavigationEnabled: false
        anchors {
            top: listHeading.bottom
            bottom: lanFooter.top
            left: parent.left
            right: parent.right
            bottomMargin: 12
        }
        clip: true
        topMargin: 4
        bottomMargin: 4
        model: Chiaki.hosts

        function selectNextHost(step) {
            const hosts = Chiaki.hosts || []
            if (!hosts.length) { currentIndex = -1; return }
            let index = currentIndex >= 0 ? currentIndex : (step > 0 ? -1 : 0)
            for (let n = 0; n < hosts.length; ++n) {
                index = (index + step + hosts.length) % hosts.length
                if (hosts[index].display) {
                    currentIndex = index
                    positionViewAtIndex(index, ListView.Contain)
                    return
                }
            }
            currentIndex = -1
        }

        function ensureCurrentHost() {
            const hosts = Chiaki.hosts || []
            if (currentIndex < 0 || !hosts[currentIndex] || !hosts[currentIndex].display)
                selectNextHost(1)
        }
        onCountChanged: ensureCurrentHost()
        onModelChanged: Qt.callLater(ensureCurrentHost)

        ScrollBar.vertical: ScrollBar {
            id: consoleScrollBar
            policy: ScrollBar.AsNeeded
            interactive: true
            hoverEnabled: true
            visible: size < 1
            opacity: 1
            width: 12
            padding: 3
            minimumSize: 0.08
            background: Rectangle {
                color: "#282634"
                radius: 6
            }
            contentItem: Rectangle {
                implicitWidth: 6
                radius: 3
                color: consoleScrollBar.pressed ? "#c284ed" : consoleScrollBar.hovered ? "#a66bd0" : "#766589"
            }
        }

        delegate: ItemDelegate {
            id: delegate
            width: ListView.view ? ListView.view.width : 0
            height: modelData.display ? 148 : 0
            visible: !!modelData.display
            padding: 0
            hoverEnabled: true
            highlighted: ListView.isCurrentItem
            readonly property bool canDelete: !!(modelData.manual || (modelData.discovered && !modelData.registered))
            readonly property bool canWake: !!(modelData.registered && !modelData.duid && !modelData.discovered)
            readonly property bool canPin: !!modelData.registered
            readonly property string consoleType: modelData.ps5 === undefined ? qsTr("Console") : modelData.ps5 ? "PS5" : "PS4"
            readonly property string statusText: modelData.discovered
                ? (modelData.state === "ready" ? qsTr("Online") : modelData.state === "standby" ? qsTr("Rest mode") : qsTr("Discovered"))
                : modelData.duid ? qsTr("Remote via PSN") : qsTr("Manual host")
            readonly property color statusColor: modelData.discovered && modelData.state === "ready" ? "#69d99c"
                : modelData.state === "standby" ? "#efbd67" : "#91b6ef"
            readonly property string addressText: modelData.address
                ? qsTr("Address: %1").arg(Chiaki.settings.streamerMode ? qsTr("hidden") : modelData.address) : ""
            readonly property string detailText: modelData.app ? qsTr("Playing: %1").arg(modelData.app)
                : modelData.mac ? qsTr("ID: %1").arg(Chiaki.settings.streamerMode ? qsTr("hidden") : modelData.mac) : ""
            readonly property string fullDetails: [
                modelData.name || consoleType, statusText,
                modelData.registered ? qsTr("Registered") : qsTr("Not registered"),
                addressText,
                modelData.mac ? qsTr("ID: %1").arg(Chiaki.settings.streamerMode ? qsTr("hidden") : modelData.mac) : "",
                modelData.app ? qsTr("Playing: %1").arg(modelData.app) : "",
                modelData.titleId ? qsTr("Title ID: %1").arg(modelData.titleId) : ""
            ].filter(function(value) { return !!value }).join("\n")
            Accessible.name: modelData.name || consoleType
            Accessible.description: statusText + (addressText ? ", " + addressText : "")
            ToolTip.visible: hovered && !pressed
            ToolTip.delay: 900
            ToolTip.text: fullDetails
            onClicked: connectToHost()

            function connectToHost() {
                if (Chiaki.session)
                    return;
                if (modelData.discovered)
                    Chiaki.connectToHost(index, modelData.name)
                else
                    Chiaki.connectToHost(index)
            }
            function wakeUpHost() {
                if (!modelData.discovered && !modelData.duid)
                    Chiaki.wakeUpHost(index)
            }
            function deleteHost() {
                if (modelData.manual)
                    root.showConfirmDialog(qsTr("Delete Console"), qsTr("Are you sure you want to delete this console?"), () => Chiaki.deleteHost(index))
                else if (modelData.discovered && !modelData.registered)
                    root.showConfirmDialog(qsTr("Hide Console"), qsTr("Are you sure you want to hide this console?") + "\n\n" + qsTr("Note: You can unhide from the Consoles section of the Settings under Hidden Consoles"), () => Chiaki.hideHost(modelData.mac, modelData.name))
            }
            function setConsolePin() { root.showConsolePinDialog(index) }

            background: Item {
                Rectangle {
                    anchors.fill: parent
                    anchors.leftMargin: 18
                    anchors.rightMargin: 28
                    anchors.topMargin: 4
                    anchors.bottomMargin: 4
                    radius: 14
                    color: delegate.highlighted ? "#30243f" : delegate.hovered ? "#292b38" : "#222530"
                    border.width: delegate.highlighted ? 2 : 1
                    border.color: delegate.highlighted ? "#a453d5" : "#373b49"
                    Rectangle {
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.topMargin: 18
                        anchors.bottomMargin: 18
                        width: 3
                        radius: 2
                        color: "#ad60e1"
                        visible: delegate.highlighted
                    }
                }
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 34
                anchors.rightMargin: 44
                anchors.topMargin: 14
                anchors.bottomMargin: 14
                spacing: 14

                Rectangle {
                    Layout.preferredWidth: delegate.width < 560 ? 54 : 80
                    Layout.preferredHeight: delegate.width < 560 ? 64 : 88
                    Layout.alignment: Qt.AlignVCenter
                    radius: 12
                    color: delegate.highlighted ? "#40304f" : "#303440"
                    Image {
                        anchors.fill: parent
                        anchors.margins: 8
                        visible: modelData.ps5 !== undefined
                        fillMode: Image.PreserveAspectFit
                        source: "image://svg/console-ps" + (modelData.ps5 ? "5" : "4") + (modelData.state === "standby" ? "#light_standby" : "#light_on")
                        sourceSize: Qt.size(width, height)
                    }
                    Label {
                        anchors.centerIn: parent
                        visible: modelData.ps5 === undefined
                        text: "?"
                        font.pixelSize: 26
                        color: "#b5afc4"
                    }
                }

                ColumnLayout {
                    id: infoColumn
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.alignment: Qt.AlignVCenter
                    spacing: 4
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 0
                        Layout.preferredHeight: 28
                        Label {
                            id: consoleName
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.min(implicitWidth, Math.max(0, parent.width - typeBadge.width - 8))
                            text: modelData.name || delegate.consoleType
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            font.pixelSize: 21
                            font.bold: true
                            color: "#f5f2fa"
                        }
                        Rectangle {
                            id: typeBadge
                            anchors.left: consoleName.right
                            anchors.leftMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            width: typeLabel.implicitWidth + 14
                            height: 22
                            radius: 6
                            color: "#3c3450"
                            Label {
                                id: typeLabel
                                anchors.centerIn: parent
                                text: delegate.consoleType
                                font.pixelSize: 12
                                font.bold: true
                                color: "#e0c8fa"
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Rectangle {
                            Layout.preferredWidth: 8
                            Layout.preferredHeight: 8
                            radius: 4
                            color: delegate.statusColor
                        }
                        Label {
                            text: delegate.statusText
                            color: delegate.statusColor
                            font.pixelSize: 14
                        }
                        Label {
                            Layout.fillWidth: true
                            visible: delegate.width >= 560
                            text: modelData.registered ? qsTr("· Registered") : qsTr("· Not registered")
                            color: "#b5afc4"
                            font.pixelSize: 14
                            elide: Text.ElideRight
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: delegate.addressText.length > 0
                        text: delegate.addressText
                        textFormat: Text.PlainText
                        color: "#c1bdcc"
                        font.pixelSize: 14
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        visible: delegate.detailText.length > 0
                        text: delegate.detailText
                        textFormat: Text.PlainText
                        color: "#aaa5b9"
                        font.pixelSize: 13
                        elide: Text.ElideRight
                    }
                }

                ColumnLayout {
                    visible: delegate.width >= 620
                    Layout.alignment: Qt.AlignVCenter
                    spacing: 2
                    HostActionButton {
                        text: modelData.manual ? qsTr("Delete") : qsTr("Hide")
                        visible: delegate.canDelete
                        controllerIcon: root.controllerButton("box")
                        showControllerIcon: delegate.highlighted
                        onClicked: delegate.deleteHost()
                    }
                    HostActionButton {
                        text: qsTr("Wake Up")
                        visible: delegate.canWake
                        controllerIcon: root.controllerButton("pyramid")
                        showControllerIcon: delegate.highlighted
                        onClicked: delegate.wakeUpHost()
                    }
                    HostActionButton {
                        text: qsTr("Update Console Pin")
                        visible: delegate.canPin
                        controllerIcon: "qrc:/icons/l1.svg"
                        showControllerIcon: delegate.highlighted
                        onClicked: delegate.setConsolePin()
                    }
                }

                ToolButton {
                    id: moreButton
                    visible: delegate.width < 620 && (delegate.canDelete || delegate.canWake || delegate.canPin)
                    Layout.alignment: Qt.AlignVCenter
                    text: "⋯"
                    font.pixelSize: 24
                    Accessible.name: qsTr("Console actions")
                    onClicked: hostActionsMenu.open()
                    Menu {
                        id: hostActionsMenu
                        y: moreButton.height
                        x: moreButton.width - width
                        MenuItem {
                            text: modelData.manual ? qsTr("Delete") : qsTr("Hide")
                            visible: delegate.canDelete
                            onTriggered: delegate.deleteHost()
                        }
                        MenuItem {
                            text: qsTr("Wake Up")
                            visible: delegate.canWake
                            onTriggered: delegate.wakeUpHost()
                        }
                        MenuItem {
                            text: qsTr("Update Console Pin")
                            visible: delegate.canPin
                            onTriggered: delegate.setConsolePin()
                        }
                    }
                }
            }
        }
    }

    ColumnLayout {
        anchors.centerIn: hostsView
        width: Math.min(360, hostsView.width - 40)
        visible: consolePane.visibleHostCount === 0
        spacing: 8
        Label {
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("No consoles found")
            font.pixelSize: 22
            font.bold: true
            color: "#e4dcec"
        }
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: Chiaki.discoveryEnabled ? qsTr("Consoles on your network will appear here.") : qsTr("Enable discovery or add a manual host to get started.")
            color: "#b5afc4"
        }
        Button {
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("Add manual host")
            onClicked: root.showManualHostDialog()
        }
    }

    Item {
        id: lanFooter
        anchors {
            left: parent.left
            right: parent.right
            bottom: parent.bottom
            leftMargin: 12
            rightMargin: 12
            bottomMargin: 12
        }
        height: Math.max(discoveryButton.height, lanShareBar.height)

        RoundButton {
            id: discoveryButton
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            icon.source: "qrc:/icons/discover-" + (checked ? "" : "off-") + "24px.svg"
            icon.width: 50
            icon.height: 50
            padding: 20
            focusPolicy: Qt.NoFocus
            checkable: true
            checked: Chiaki.discoveryEnabled
            onToggled: Chiaki.discoveryEnabled = !Chiaki.discoveryEnabled
            Material.background: Material.accent
        }

        Rectangle {
            id: lanShareBar
            property bool compact: width < 640
            anchors {
                left: discoveryButton.right
                leftMargin: 12
                right: parent.right
                bottom: parent.bottom
            }
            height: shareLayout.implicitHeight + 24
            color: "#1b202b"
            radius: 8
            z: 0

            GridLayout {
                id: shareLayout
                anchors.fill: parent
                anchors.margins: 12
                columns: lanShareBar.compact ? 1 : 2
                columnSpacing: 16
                rowSpacing: 8

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 3

                    Label {
                        text: Chiaki.lanShareUrl.length > 0 ? "LAN browser server running" : "LAN browser server unavailable"
                        color: Chiaki.lanShareUrl.length > 0 ? "#9be7b0" : "#ff7777"
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                    }

                    Label {
                        visible: Chiaki.lanShareUrl.length > 0
                        text: Chiaki.lanShareUrl
                        textFormat: Text.PlainText
                        color: "#ffffff"
                        font.pixelSize: 14
                        Layout.fillWidth: true
                        wrapMode: Text.WrapAnywhere
                    }

                    Label {
                        visible: Chiaki.lanShareUrl.length > 0
                        text: qsTr("Network users can view and request control")
                        color: "#d7bb84"
                        font.pixelSize: 11
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                    }
                }

                GridLayout {
                    columns: lanShareBar.width < 300 ? 1 : 2
                    columnSpacing: 12
                    rowSpacing: 4
                    Layout.fillWidth: lanShareBar.compact

                    ColumnLayout {
                        spacing: 0
                        Label {
                            text: "saaiqSAS Variant"
                            font.bold: true
                            font.pixelSize: 12
                            color: "white"
                        }
                        Label {
                            text: "assisted by Codex"
                            font.pixelSize: 9
                            color: "#c8c0d0"
                        }
                    }


                    Button {
                        text: "Copy link"
                        enabled: Chiaki.lanShareUrl.length > 0
                        onClicked: Chiaki.copyLanShareUrl()
                    }
                }
            }
        }
    }

}
