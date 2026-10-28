// SPDX-License-Identifier: Apache-2.0
//
// QueMusic пример функционального плагина · плавающая карточка воспроизведения
// Демонстрирует: крепление интерфейса в activate() (к этому моменту интерфейс хоста готов),
// асинхронную загрузку собственного QML по url, проброс api в панель — панель сама может читать
// приватные настройки и снимать себя.
import QtQuick

QtObject {
    id: plugin

    property QtObject api                // внедряется хостом
    property var card: null              // api.mount возвращает асинхронный Loader

    function activate(): void {
        if (card)
            return;
        // props вступают в силу до Component.onCompleted панели
        card = api.mount("window.overlay", api.pluginUrl + "panel.qml", { api: api });
    }
}
