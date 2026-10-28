// SPDX-License-Identifier: Apache-2.0
//
// QueMusic пример функционального плагина · пародийная реклама (шутка, всё вымышлено)
// Забивает все четыре точки расширения: VIP-значок в заголовке, «Удача сегодня» в нижней панели,
// легендарную карточку в боковой панели, бегущую строку в оверлее + всплывающее окно «Сегодняшняя
// рекомендация».
// Картинка рекламы читается из assets/ad.jpg — замените на свою легальную (в плагине нарисованные/
// сгенерированные материалы).
// Демонстрирует: синхронное крепление Component (в заголовке обязательно), асинхронное крепление по
// url + проброс props, приватные настройки, саморазгрузку через api.unmount.
pragma ComponentBehavior: Bound

import QtQuick
import QueMusic 1.0

QtObject {
    id: plugin

    property QtObject api

    property var banner: null            // бегущая строка в оверлее (api.mount возвращает асинхронный Loader)
    property var popup: null             // всплывающее окно «Сегодняшняя рекомендация»

    function activate(): void {
        // Весь заголовок — зона перетаскивания окна: вешаем при инициализации, затем хост помечает «кликабельным»
        api.mount("titlebar", vipBadge);
        api.mount("player", luckyButton);
        api.mount("sidebar.bottom", sideCard);

        banner = api.mount("window.overlay", api.pluginUrl + "banner.qml", { api: api });
        // как у настоящей рекламы: сперва пауза, потом «бац» — и выскочило
        popupTimer.start();
    }

    function showPopup(): void {
        if (popup)
            return;
        popup = api.mount("window.overlay", api.pluginUrl + "popup.qml", { api: api });
    }

    // После закрытия окна клик по VIP-значку вызовет его снова — удобно смотреть повторно
    function reopenPopup(): void {
        if (popup) {
            api.unmount(popup);
            popup = null;
        }
        showPopup();
    }

    property Timer popupTimer: Timer {
        interval: 1600
        onTriggered: plugin.showPopup()
    }

    // ---------- заголовок: дышащий VIP-значок ----------
    property Component vipBadge: Component {
        Item {
            width: 46
            height: 40

            Rectangle {
                anchors.centerIn: parent
                width: 36
                height: 25
                radius: 6
                border.width: 1
                border.color: "#fff6cc"
                gradient: Gradient {
                    GradientStop { position: 0.0; color: "#fff3b0" }
                    GradientStop { position: 0.5; color: "#ffb800" }
                    GradientStop { position: 1.0; color: "#e07b00" }
                }

                Text {
                    anchors.centerIn: parent
                    text: "VIP"
                    color: "#7a2b00"
                    font.pixelSize: 14
                    font.bold: true
                    font.italic: true
                }

                SequentialAnimation on opacity {
                    loops: Animation.Infinite
                    NumberAnimation { to: 0.6; duration: 720; easing.type: Easing.InOutQuad }
                    NumberAnimation { to: 1.0; duration: 720; easing.type: Easing.InOutQuad }
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        plugin.api.toast("VIP-привилегия активирована: пересмотреть «Сегодняшнюю рекомендацию»", 1);
                        plugin.reopenPopup();
                    }
                }
            }
        }
    }

    // ---------- нижняя панель: удача сегодня ----------
    property Component luckyButton: Component {
        SButton {
            width: 40
            height: 40
            radius: 40
            iconCharacter: "\uf0e7"
            iconColor: "#ffb800"
            buttonColor: "transparent"
            hoverColor: Style.themes.hoverColor
            shadowEnabled: false
            tipText: "Удача сегодня · жми и получи"
            onClicked: plugin.api.toast("Поздравляем, вы вытянули Меч-драконоборец ×1 (его не существует)", 1)
        }
    }

    // ---------- боковая панель: легендарная карточка ----------
    property Component sideCard: Component {
        Rectangle {
            id: card
            width: parent ? parent.width : 180
            height: 214
            radius: 10
            clip: true
            border.width: 2
            border.color: "#ffcc33"
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#c40000" }
                GradientStop { position: 1.0; color: "#4d0000" }
            }

            // рекламная картинка сверху (нет картинки — самописный красный диагональный фон)
            Image {
                id: cardImage
                width: parent.width
                height: 88
                source: plugin.api ? plugin.api.pluginUrl + "assets/ad.jpg" : ""
                sourceSize: Qt.size(720, 720)
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                visible: status === Image.Ready
                onStatusChanged: if (status === Image.Error) cardImage.source = ""
            }

            Rectangle {
                width: parent.width
                height: 88
                visible: !cardImage.visible
                gradient: Gradient {
                    GradientStop { position: 0.0; color: "#7a0000" }
                    GradientStop { position: 1.0; color: "#2b0000" }
                }

                Repeater {
                    model: 6
                    Rectangle {
                        required property int index
                        width: 26
                        height: 200
                        x: index * 34 - 10
                        y: -60
                        rotation: 24
                        color: "#22ffd200"
                    }
                }
            }

            // крупный текст поверх картинки (три смещённых слоя дают дешёвый объём)
            Text {
                x: -1
                y: 13
                width: parent.width
                text: "Легенда с высоким дропом"
                horizontalAlignment: Text.AlignHCenter
                color: "#000000"
                font.pixelSize: 24
                font.bold: true
                font.italic: true
            }
            Text {
                x: 2
                y: 15
                width: parent.width
                text: "Легенда с высоким дропом"
                horizontalAlignment: Text.AlignHCenter
                color: "#ff8a00"
                font.pixelSize: 24
                font.bold: true
                font.italic: true
            }
            Text {
                y: 14
                width: parent.width
                text: "Легенда с высоким дропом"
                horizontalAlignment: Text.AlignHCenter
                color: "#ffe066"
                font.pixelSize: 24
                font.bold: true
                font.italic: true
                style: Text.Outline
                styleColor: "#6b0000"
            }

            Column {
                anchors.top: cardImage.bottom
                anchors.topMargin: 8
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 4

                Text {
                    width: parent.width
                    text: "1 удар = 999 · вход дарит полный VIP"
                    color: "#fff3b0"
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
                Text {
                    width: parent.width
                    text: "Всё добывается с фермы · инготы сыплются как из ведра"
                    color: "#ffd6a0"
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }

                Rectangle {
                    width: parent.width
                    height: 32
                    radius: 8
                    border.width: 1
                    border.color: "#fff6cc"
                    gradient: Gradient {
                        GradientStop { position: 0.0; color: "#ffe066" }
                        GradientStop { position: 1.0; color: "#ff9d00" }
                    }
                    Text {
                        anchors.centerIn: parent
                        text: "Играть сейчас"
                        color: "#7a2b00"
                        font.pixelSize: 14
                        font.bold: true
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: plugin.api.toast("Открываем официальный сайт легенды… сайта нет, только это сообщение", 0)
                    }
                }
            }

            // наклонная метка «Ограничено» в левом верхнем углу
            Rectangle {
                x: -22
                y: 14
                width: 90
                height: 20
                rotation: -32
                color: "#ff2d2d"
                Text {
                    anchors.centerIn: parent
                    text: "Ограничено"
                    color: "#ffffff"
                    font.pixelSize: 12
                    font.bold: true
                }
            }
        }
    }
}
