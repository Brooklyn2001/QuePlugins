// SPDX-License-Identifier: Apache-2.0
//
// Нижняя строка-бегущая реклама: крепится над нижней панелью, текст бесконечно катится справа налево.
// Демонстрирует: позиционирование по размерам api.window в оверлее (Loader, созданный api.mount, сам нулевого размера).
import QtQuick
import QueMusic 1.0

Item {
    id: banner

    property QtObject api

    readonly property real winW: api && api.window ? api.window.width : 1280
    readonly property real winH: api && api.window ? api.window.height : 800
    readonly property string adText: "1 удар = 999 · высокий дроп · жми и получи Меч-драконоборец · вход дарит полный VIP · инготы сыплются из ведра · всё добывается с фермы · легенда дня с высоким дропом · зашёл — и ты уже главный · "

    x: 0
    y: winH - 158                      // поднята над нижней панелью, чтобы не перекрывать элементы управления
    width: winW
    height: 34

    Rectangle {
        anchors.fill: parent
        border.width: 1
        border.color: "#ffcc33"
        gradient: Gradient {
            GradientStop { position: 0.0; color: "#7d0000" }
            GradientStop { position: 0.5; color: "#c40000" }
            GradientStop { position: 1.0; color: "#7d0000" }
        }
    }

    // бегущая строка: два экземпляра текста стыкуются, доезжая до конца — сбрасываем, визуально бесшовно
    Item {
        id: viewport
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 108
        clip: true

        property real offset          // движение задаётся NumberAnimation ниже

        Text {
            id: ticker
            x: viewport.width - viewport.offset
            y: (viewport.height - height) / 2
            text: banner.adText + banner.adText
            color: "#ffe066"
            font.pixelSize: 15
            font.bold: true
            style: Text.Outline
            styleColor: "#5a0000"
        }

        NumberAnimation on offset {
            from: 0
            to: viewport.width + ticker.width / 2
            duration: 18000
            loops: Animation.Infinite
        }
    }

    // справа: VIP-значок + закрыть
    Row {
        anchors.right: parent.right
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        spacing: 6

        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: 44
            height: 20
            radius: 5
            border.width: 1
            border.color: "#fff6cc"
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#fff3b0" }
                GradientStop { position: 1.0; color: "#ff9d00" }
            }
            Text {
                anchors.centerIn: parent
                text: "VIP"
                color: "#7a2b00"
                font.pixelSize: 12
                font.bold: true
                font.italic: true
            }
        }

        SButton {
            anchors.verticalCenter: parent.verticalCenter
            width: 22
            height: 22
            radius: 11
            iconSize: 9
            iconCharacter: "\uf00d"
            buttonColor: "#66000000"
            hoverColor: "#99ffffff"
            iconColor: "#ffe066"
            shadowEnabled: false
            tipText: "Убрать эту рекламу"
            onClicked: banner.api.unmount(banner.parent)
        }
    }
}
