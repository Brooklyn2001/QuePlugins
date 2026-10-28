// SPDX-License-Identifier: Apache-2.0
//
// QueMusic пример функционального плагина · «Недавно прослушанное» в боковой панели
// Демонстрирует: крепление интерфейса в sidebar.bottom (Column, участвует в раскладке — не пишите anchors);
// привязку к данным публичного синглтона Playback; клик переключает трек через интерфейс Playback.
pragma ComponentBehavior: Bound

import QtQuick
import QueMusic 1.0

QtObject {
    id: plugin

    property QtObject api                    // внедряется хостом (раньше Component.onCompleted)

    property Component recentBox: Component {
        Column {
            id: box
            width: parent ? parent.width : 180
            spacing: 2

            Text {
                width: box.width
                topPadding: 6
                bottomPadding: 2
                text: "Недавно прослушанное"
                color: Style.themes.textColor
                font.pixelSize: Style.settings.textTip
                font.bold: true
            }

            // Только последние 5: когда model передаётся числом, в delegate берём index и достаём строку через get()
            Repeater {
                model: Math.min(5, Playback.history.count)

                delegate: Item {
                    id: row
                    required property int index

                    readonly property var entry: Playback.history.get(index) || ({})

                    width: box.width
                    height: 28

                    Rectangle {
                        anchors.fill: parent
                        radius: Style.settings.labelRadius / 2
                        color: hover.containsMouse ? Style.themes.hoverColor : "transparent"
                    }

                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        verticalAlignment: Text.AlignVCenter
                        text: (row.index + 1) + ". " + (row.entry.title || "")
                        color: Style.themes.textColor
                        elide: Text.ElideRight
                        font.pixelSize: Style.settings.textTip
                    }

                    MouseArea {
                        id: hover
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        // элемент очереди: { name, path, songer, source }
                        onClicked: Playback.playItem({ name: row.entry.title || "",
                                                       path: row.entry.path,
                                                       songer: row.entry.artist || "",
                                                       source: row.entry.source })
                    }
                }
            }
        }
    }

    Component.onCompleted: api.mount("sidebar.bottom", recentBox)
}
