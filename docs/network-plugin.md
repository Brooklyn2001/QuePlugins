# Спецификация плагина «музыкальный источник» (Network/, apiVersion 1)

Плагины `Network/` добавляют в QueMusic стриминговые платформы (Яндекс Музыка, VK Music
и т.п.). В отличие от лирики/функций это **нативный C++ DLL-плагин**, а не чистый QML:
платформам нужен C++-уровень (подписанные URL потоков, OAuth-токен).

Хост загружает все `.dll` из `plugins/network/` (папка рядом с exe, затем `%APPDATA%`),
проверяет IID `org.QueMusic.MusicSourcePlugin` через `QPluginLoader`, создаёт экземпляр
`IMusicSourcePlugin` и подключает его как ещё один источник музыки (после встроенных
Кугу/Нетизы/Бибили, у которых источники 0/1/2). Вкл/выкл источника = вкл/выкл плагина
в настройках «Плагины → Музыкальные источники».

## Структура папки

```
Network/yandex-music/
  info.json                 Метаданные для реестра плагинов (обязательно)
  CMakeLists.txt            Сборка DLL-плагина (интерфейс + реализация)
  yandexmusicplugin.h/.cpp  Реализация IMusicSourcePlugin
  yandexmusicapiclient.h/.cpp  HTTP-клиент платформы
  yandexmusicalbum.h/.cpp      Модели и парсеры JSON платформы
  resources/…               Ресурсы (иконка, превью), опционально
```

`info.json`:

```json
{
  "apiVersion": 1,
  "type": "network",
  "id": "yandex-music",
  "name": "Яндекс Музыка",
  "author": "QueMusic",
  "version": "1.0.0",
  "description": "...",
  "sourceIndex": 3
}
```

`id` — только строчные латинские буквы, цифры, `-`, `_`; он же используется как ключ
настроек включения плагина. `sourceIndex` должен быть `>= 3` (0/1/2 заняты ядром) и не
совпадать с уже загруженными плагинами.

> Примечание: `info.json` для Network-плагина носит информационный характер (реестр
> репозитория). Загрузку хост выполняет по метаданным `Q_PLUGIN_METADATA` в DLL, а не по
> полю `entry` — поэтому здесь нет `entry` (нет QML-точки входа).

## Сборка DLL

Плагин собирается как `MODULE`-библиотека и должен линковаться с **той же версией Qt**,
что и хост (ABI-совместимость). Единственный заголовок хоста, который нужен плагину, —
`IMusicSourcePlugin.h` (интерфейс). Укажите путь к исходникам кугимьюзика в
`QUEMUSIC_SOURCE_DIR` (по умолчанию — соседняя папка `../QueMusic`).

```cmake
find_package(Qt6 REQUIRED COMPONENTS Core Network)

# IMusicSourcePlugin.h — QObject с Q_OBJECT: moc генерим вручную, т.к. заголовок
# лежит вне каталога плагина и AUTOMOC его не обрабатывает.
qt6_wrap_cpp(INTERFACE_MOC "${QUEMUSIC_SOURCE_DIR}/cpp/plugins/musicsource/IMusicSourcePlugin.h")

add_library(YandexMusicPlugin MODULE
    yandexmusicplugin.cpp
    yandexmusicapiclient.cpp
    yandexmusicalbum.cpp
    ${INTERFACE_MOC}
)
target_include_directories(YandexMusicPlugin PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${QUEMUSIC_SOURCE_DIR}/cpp"
)
target_link_libraries(YandexMusicPlugin PRIVATE Qt6::Core Qt6::Network)
```

Класс плагина объявляет `Q_PLUGIN_METADATA` и `Q_INTERFACES`:

```cpp
class YandexMusicPlugin : public IMusicSourcePlugin {
  Q_OBJECT
  Q_PLUGIN_METADATA(IID QueMusicMusicSourcePlugin_iid)
  Q_INTERFACES(IMusicSourcePlugin)
  ...
};
```

## Интерфейс IMusicSourcePlugin

Заголовок: `cpp/plugins/musicsource/IMusicSourcePlugin.h` в хост-репозитории.

### Метаданные

| Метод | Назначение |
| --- | --- |
| `id()` | латиница, напр. `"yandex-music"` |
| `displayName()` | отображаемое имя, напр. `"Яндекс Музыка"` |
| `version()` | версия плагина |
| `sourceIndex()` | индекс источника (`>= 3`) |
| `sourceColor()` | цвет платформы для UI выбора источника; `""` = по умолчанию |
| `authState()` | `"none"` — не вошёл; `"ready:<uid>"` — вошёл |
| `hasAuth()` | есть ли действующий токен |

### Конфигурация и авторизация

| Метод | Назначение |
| --- | --- |
| `loadSettings()` | читает токен и прочие настройки плагина (QSettings), запускает асинхронную проверку токена |
| `getOAuthUrl()` | ссылка для входа в браузере; `""` если вход не нужен |
| `setToken(token)` | сохраняет токен (QSettings), валидирует его |
| `logout()` | сбрасывает токен |

Токен плагин хранит сам в `QSettings`, например ключ `Plugins/yandex-music/token`.
Валидацию токена (`/account/status` + uid) делайте асинхронно; по завершении эмитьте
сигнал `authStateChanged()`, чтобы хост обновил UI настроек.

### API источника и сигнал результата

Методы зеркалят одноимённые методы ядра (KugouApi/NeteaseCloudApi/BilibiliApi). Для первой
итерации достаточно реализовать минимум:

| Метод | Назначение |
| --- | --- |
| `searchSongs(keyword, type, page, pageSize)` | поиск треков |
| `getMusicInfo(hash, type)` | получить стрим-URL (`type` 0 = play, 1 = download) |
| `getLyricInfo(hash, duration)` | текст песни |

Все результаты возвращаются одним сигналом:

```cpp
void resultReady(const QString &action, const QVariant &data, int source);
```

Формат `data` для каждого action совпадает с тем, что шлют встроенные платформы
(см. `api/ApiCommon.h`), поэтому хост обрабатывает его без изменений:

- **`searchSongs`** → `{ "info": [ { "title", "artist", "cover", "hash",
  "hashhq", "hashsq", "paytype"(0|3), "duration"(сек), "album", "playcount" }, ... ] }`
- **`getMusicInfo`** → `{ "url", "backup_url", "songName", "author_name",
  "album_img", "timeLength"(сек), "hash", "type", ("fileName" для type=1) }`
- **`getLyricInfo`** → `{ "hash", "info": [ { "time"(мс), "text" }, ... ],
  "translate": [...] }`

`hash` — это идентификатор трека платформы (для Яндекса — числовой `trackId`), тот же,
что возвращён в списке поиска; ядро отдаёт его обратно в `getMusicInfo`/`getLyricInfo`.

### Обработка ошибок

При транспортном/сетевом сбое **обязательно** добавьте в `data` ключ `error`
(например `{ "error": 1 }`), иначе хост посчитает пустой ответ «нет данных» и покажет
неверное сообщение (например «纯音乐» вместо ошибки сети). В `getMusicInfo` при
отсутствии играбельного URL можно дополнительно указать `errReason`
(«vip» / «unavailable» / «network»), по которому ядро подберёт сообщение.

## Размещение

После сборки положите DLL в `plugins/network/` рядом с exe или в `%APPDATA%/…/plugins/network`
и нажмите «Пересканировать» в настройках источника. Плагин появится в списке
музыкальных источников с тумблером вкл/выкл и кнопкой входа (если `getOAuthUrl()` непустой).

## Отправка плагина

1. Создайте папку `Network/<id>/` со структурой выше.
2. Приложите `CMakeLists.txt` (сборка DLL) и `info.json`.
3. Пришлите PR; по возможности — найденный `plugins/network/` бинарник или инструкцию сборки.
