// SPDX-License-Identifier: Apache-2.0
//
// QueMusic плагин экрана лирики · базовый пример
// Раскладка: слева обложка + название / исполнитель, справа список лирики (ListView, текущая строка
// по центру, увеличена, с построчной подсветкой).
// Только import QtQuick — пишите внедряемые хостом свойства с теми же именами, не опираясь
// на внутреннюю реализацию хоста.
pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Effects

Item {
    id: root

    // ---------- внедряется хостом (объявляйте только нужное) ----------
    property real position: 0            // прогресс воспроизведения, мс
    property var lyricsModel: []         // { time, text, info, isOther }
    property var translateModel: []      // { time, text }, тот же индекс, что у лирики
    property int currentIndex: 0         // индекс текущей строки (хранит хост)
    property int lyricMove: 0            // калибровка позиции пользователем, мс
    property bool openTranslate: true
    property string title: ""
    property string artist: ""
    property string coverUrl: ""
    property color mainColor: "#00ee66"
    property color secondColor: "#00b1ee"
    property color thirdColor: "#9d4edd"
    property int lyricSize: 10           // «стандартный размер лирики» 0..20

    // ---------- производные ----------
    readonly property real margin: Math.max(28, width * 0.045)
    readonly property real coverSize: Math.min(width * 0.24, height * 0.44)
    readonly property int fontSize: 16 + lyricSize
    readonly property real lyricTime: position + lyricMove

    // ---------- фон: градиент основного цвета + затемнение для читаемости лирики ----------
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.darker(root.mainColor, 2.6) }
            GradientStop { position: 0.5; color: Qt.darker(root.secondColor, 2.8) }
            GradientStop { position: 1.0; color: Qt.darker(root.thirdColor, 2.0) }
        }
    }
    Rectangle {
        anchors.fill: parent
        color: "#77000000"
    }

    // ---------- слева: обложка + название / исполнитель ----------
    Column {
        id: leftPane
        x: root.margin
        width: Math.min(root.width * 0.3, root.coverSize * 1.6)
        anchors.verticalCenter: parent.verticalCenter
        spacing: 20

        Item {
            id: coverBox
            anchors.horizontalCenter: parent.horizontalCenter
            width: root.coverSize
            height: root.coverSize

            // Скошенная обложка: Image как источник, MultiEffect с маской-прямоугольником
            Image {
                id: coverSource
                anchors.fill: parent
                visible: false
                source: root.coverUrl
                sourceSize: Qt.size(512, 512)
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
            }
            Rectangle {
                id: coverMask
                anchors.fill: parent
                radius: 18
                color: "#ff000000"
                visible: false
                layer.enabled: true
            }
            MultiEffect {
                anchors.fill: parent
                source: coverSource
                maskEnabled: true
                maskSource: coverMask
                maskThresholdMin: 0.5
                maskSpreadAtMin: 1.0
            }
        }

        Column {
            width: parent.width
            spacing: 6

            Text {
                id: titleText
                width: parent.width
                text: root.title
                color: "#f2f2f2"
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                font.pixelSize: Math.max(18, root.fontSize * 1.1)
                font.bold: true
            }
            Text {
                width: parent.width
                text: root.artist
                color: "#b0b0b0"
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                font.pixelSize: Math.max(13, root.fontSize * 0.72)
            }
        }
    }

    // ---------- справа: список лирики ----------
    ListView {
        id: lyricView
        x: leftPane.x + leftPane.width + root.margin
        width: root.width - x - root.margin
        height: root.height
        clip: true
        reuseItems: true
        model: root.lyricsModel
        currentIndex: root.currentIndex
        highlightMoveDuration: 280
        highlightRangeMode: ListView.ApplyRange
        preferredHighlightBegin: height * 0.42
        preferredHighlightEnd: height * 0.58
        boundsBehavior: Flickable.StopAtBounds
        cacheBuffer: height

        delegate: Item {
            id: line
            required property var modelData
            required property int index

            readonly property bool isCurrent: index === root.currentIndex
            readonly property bool hasTranslate: root.openTranslate
                                                 && index < root.translateModel.length
                                                 && (root.translateModel[index].text || "") !== ""

            width: lyricView.width
            height: lineText.height + (hasTranslate ? transText.height + 6 : 0) + 20

            Text {
                id: lineText
                width: parent.width
                // Только текущая строка строится rich text для подсветки: остальные — чистый текст,
                // чтобы держать накладные расходы в узде
                textFormat: line.isCurrent ? Text.RichText : Text.PlainText
                text: line.isCurrent ? root.lineHtml(line.modelData, root.lyricTime)
                                     : (line.modelData.text || "")
                color: line.isCurrent ? "#ffffff" : "#8a8a8a"
                wrapMode: Text.Wrap
                font.pixelSize: line.isCurrent ? root.fontSize * 1.2 : root.fontSize
                font.bold: line.isCurrent
                opacity: line.isCurrent ? 1.0 : 0.75
                Behavior on opacity { NumberAnimation { duration: 180 } }
                Behavior on font.pixelSize { NumberAnimation { duration: 180 } }
            }

            Text {
                id: transText
                anchors.top: lineText.bottom
                anchors.topMargin: 4
                width: parent.width
                visible: line.hasTranslate
                text: line.hasTranslate ? root.translateModel[line.index].text : ""
                color: "#9a9a9a"
                elide: Text.ElideRight
                font.pixelSize: root.fontSize * 0.8
            }
        }
    }

    // Нет лирики (инструментал / ещё не подгрузилась) — подсказка
    Text {
        x: lyricView.x
        y: root.height * 0.45
        width: lyricView.width
        visible: root.lyricsModel.length === 0
        text: root.title + (root.artist ? "  ·  " + root.artist : "")
        color: "#d8d8d8"
        elide: Text.ElideRight
        horizontalAlignment: Text.AlignHCenter
        font.pixelSize: root.fontSize
    }

    // ---------- построчная подсветка (только текущая строка) ----------
    // У каждого слова в info свой тайминг; уже спетое — цветом темы, неспетое — серым
    function lineHtml(line: var, pos: real): string {
        if (!line)
            return "";
        const words = line.info || [];
        if (words.length === 0)
            return escapeHtml(line.text || "");
        const sung = "#" + root.mainColor.toString().slice(-6);
        let html = "";
        for (let i = 0; i < words.length; ++i) {
            const color = pos >= words[i].time ? sung : "#9a9a9a";
            html += "<font color=\"" + color + "\">" + escapeHtml(words[i].text || "") + "</font>";
        }
        return html;
    }

    function escapeHtml(text: var): string {
        return String(text).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
    }
}
