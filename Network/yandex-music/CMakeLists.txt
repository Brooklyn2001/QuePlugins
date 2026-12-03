cmake_minimum_required(VERSION 3.16)
project(QueMusicYandexMusicPlugin LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# Каталог исходников хоста QueMusic: нужен только для IMusicSourcePlugin.h
# (интерфейс плагина). По умолчанию указываем на соседний репозиторий QueMusic.
set(QUEMUSIC_SOURCE_DIR
    "${CMAKE_CURRENT_LIST_DIR}/../../../QueMusic"
    CACHE PATH "Path to QueMusic source tree (contains cpp/plugins/musicsource)")

# Плагины-источники хост ищет в <exe>/plugins/network. Сюда кладём DLL при сборке.
set(PLUGIN_OUTPUT_DIR "${CMAKE_BINARY_DIR}/plugins/network"
    CACHE PATH "Destination directory for the built plugin DLL")

find_package(Qt6 REQUIRED COMPONENTS Core Network)

# Интерфейс IMusicSourcePlugin.h лежит вне каталога плагина (в хост-репо),
# а это QObject-класс с Q_OBJECT: его moc-код нужно сгенерить вручную,
# т.к. AUTOMOC не обрабатывает заголовки из внешних директорий.
qt6_wrap_cpp(INTERFACE_MOC
    "${QUEMUSIC_SOURCE_DIR}/cpp/plugins/musicsource/IMusicSourcePlugin.h"
)

add_library(YandexMusicPlugin MODULE
    yandexmusicplugin.cpp
    yandexmusicapiclient.cpp
    yandexmusicalbum.cpp
    $<$<PLATFORM_ID:Windows>:yandexmusic.rc>
    ${INTERFACE_MOC}
)
target_include_directories(YandexMusicPlugin PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../common"
    "${QUEMUSIC_SOURCE_DIR}/cpp"
)
target_link_libraries(YandexMusicPlugin PRIVATE Qt6::Core Qt6::Network)

set_target_properties(YandexMusicPlugin PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    LIBRARY_OUTPUT_DIRECTORY "${PLUGIN_OUTPUT_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${PLUGIN_OUTPUT_DIR}"
)

install(TARGETS YandexMusicPlugin
    LIBRARY DESTINATION plugins/network
    RUNTIME DESTINATION plugins/network
)
