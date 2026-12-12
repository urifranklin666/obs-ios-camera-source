import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: window
    width: 380
    height: 270
    minimumWidth: 380
    maximumWidth: 380
    minimumHeight: 270
    maximumHeight: 270
    visible: true
    title: "HiJakk"
    color: "#141417"

    Material.theme: Material.Dark
    Material.accent: theme.accent
    Material.roundedScale: theme.radius

    Shortcut { sequence: "Q"; context: Qt.ApplicationShortcut; onActivated: window.close() }
    Shortcut {
        sequence: "Space"
        context: Qt.ApplicationShortcut
        enabled: !help.opened
        onActivated: backend.toggle()
    }
    Shortcut {
        sequence: "?"
        context: Qt.ApplicationShortcut
        onActivated: help.opened ? help.close() : help.open()
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 22
        spacing: 12
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        Label {
            text: "HiJakk"
            font.pixelSize: 27
            font.weight: Font.DemiBold
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: statusColumn.implicitHeight + 28
            color: "#202024"
            border.color: "#333339"
            radius: theme.radius

            ColumnLayout {
                id: statusColumn
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: 14
                spacing: 5

                RowLayout {
                    spacing: 8
                    Rectangle {
                        width: 8
                        height: width
                        radius: width / 2
                        color: backend.live ? theme.accent : "#85858d"
                    }
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        font.weight: Font.DemiBold
                        text: backend.live ? qsTr("Camera live")
                              : backend.running ? qsTr("Waiting for iPhone video")
                              : qsTr("Camera stopped")
                    }
                }

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: "#b5b5be"
                    text: backend.error || (backend.live ? qsTr("Select HiJakk in your video app.")
                          : !backend.device ? qsTr("Set up the HiJakk virtual webcam to get started.")
                          : qsTr("Connect your iPhone and open Camera for OBS Studio."))
                }
            }
        }

        Item { Layout.fillHeight: true }

        RowLayout {
            Layout.fillWidth: true
            Button {
                id: shortcuts
                text: "?"
                Accessible.name: qsTr("Keyboard shortcuts")
                onClicked: help.open()
            }
            Item { Layout.fillWidth: true }
            Button {
                highlighted: true
                enabled: backend.ready && !backend.busy
                text: backend.running ? qsTr("Stop camera") : qsTr("Start camera")
                onClicked: backend.toggle()
            }
        }
    }

    Dialog {
        id: help
        anchors.centerIn: parent
        title: qsTr("Keyboard shortcuts")
        standardButtons: Dialog.Close
        ColumnLayout {
            Label { text: qsTr("Space  ·  Start or stop camera") }
            Label { text: qsTr("Q  ·  Close window") }
        }
    }
}
