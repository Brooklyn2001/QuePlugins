// SPDX-License-Identifier: Apache-2.0
//
// Сама плавающая карточка: загружается now-playing.qml через api.mount(url) асинхронно,
// parent — тот самый Loader, поэтому «Закрыть» может снять себя одним api.unmount(parent).
// Позиция хранится в приватных настройках плагина (api.settings) — при следующем запуске она на том же месте.
import QtQuick
import QueMusic 1.0

Rectangle {
    id: card

    property QtObject api                // интерфейс хоста, проброшенный из входного плагина

    readonly property int gap: 24
    readonly property bool playing: Playback.player.playing
    readonly property string cover: Playback.player.urlStr || "qrc:/QueMusic/resources/app/musicpic.png"

    width: 304
    height: 92
    radius: 16
    color: Style.themes.containColor
    border.width: 1
    border.color: Style.themes.sideColor

    Component.onCompleted: {
        const sx = Number(api.settings.value("x", -1));
        const sy = Number(api.settings.value("y", -1));
        if (sx >= 0 && sy >= 0) {
            x = sx;
            y = sy;
        } else {
            // Верхний слой вешает Loader нулевого размера, позицию считаем по главному окну
            const w = api.window ? api.window.width : width + gap * 2;
            const h = api.window ? api.window.height : height + gap * 2;
            x = w - width - gap;
            y = h - height - gap;
        }
    }

    // Перетаскивание всей карточки, позицию запоминаем в момент отпускания
    DragHandler {
        target: card
        onActiveChanged: {
            if (active || !card.api)
                return;
            card.api.settings.setValue("x", card.x);
            card.api.settings.setValue("y", card.y);
        }
    }

    QPicture {
        id: coverPic
        x: 12
        width: 64
        height: 64
        radius: 12
        anchors.verticalCenter: parent.verticalCenter
        source: card.cover
        sourceSize: Qt.size(160, 160)
    }

    Column {
        id: info
        x: coverPic.x + coverPic.width + 12
        width: card.width - x - 116
        anchors.verticalCenter: parent.verticalCenter
        spacing: 4

        Text {
            width: parent.width
            text: Playback.musicTitle
            color: Style.themes.fontColor
            elide: Text.ElideRight
            font.pixelSize: Style.settings.textmain
            font.bold: true
        }
        Text {
            width: parent.width
            text: Playback.musicArtist
            color: Style.themes.textColor
            elide: Text.ElideRight
            font.pixelSize: Style.settings.textTip
        }
        Text {
            width: parent.width
            text: Playback.fmt(Playback.player.position) + " / "
                  + Playback.fmt(Playback.player.duration)
            color: Style.themes.textColor
            font.pixelSize: Style.settings.textTip
        }
    }

    // Управление воспроизведением: напрямую через публичные интерфейсы Playback,
    // иконка следует за состоянием воспроизведения
    Row {
        anchors.right: parent.right
        anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2

        SButton {
            width: 32
            height: 32
            radius: 16
            iconSize: 13
            iconCharacter: "\uf048"
            buttonColor: "transparent"
            hoverColor: Style.themes.hoverColor
            iconColor: Style.themes.textColor
            onClicked: Playback.previous()
        }
        SButton {
            width: 34
            height: 34
            radius: 17
            iconSize: 14
            iconCharacter: card.playing ? "\uf04c" : "\uf04b"
            buttonColor: Style.primaryBlurColor
            hoverColor: Style.themes.hoverColor
            iconColor: Style.themes.themeColor
            onClicked: Playback.togglePlay()
        }
        SButton {
            width: 32
            height: 32
            radius: 16
            iconSize: 13
            iconCharacter: "\uf051"
            buttonColor: "transparent"
            hoverColor: Style.themes.hoverColor
            iconColor: Style.themes.textColor
            onClicked: Playback.next(false)
        }
    }

    // Закрыть: снять несущий себя Loader (то есть parent)
    SButton {
        x: parent.width - width + 6
        y: -6
        width: 24
        height: 24
        radius: 12
        iconSize: 10
        iconCharacter: "\uf00d"
        buttonColor: Style.themes.primaryColor
        borderWidth: 1
        borderColor: Style.themes.sideColor
        iconColor: Style.themes.textColor
        tipText: "Закрыть карточку"
        onClicked: card.api.unmount(card.parent)
    }
}
