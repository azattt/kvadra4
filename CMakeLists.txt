cmake_minimum_required(VERSION 3.14)
project(MediaScanner VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

# Скачиваем ZIP-архив с заголовочными файлами nlohmann/json
FetchContent_Declare(
    json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/include.zip
    URL_HASH SHA256=b8cb0ef2dd7f57f18933997c9934bb1fa962594f701cd5a8d3c2c80541559372
)

FetchContent_MakeAvailable(json)

# Поиск библиотеки потоков (требуется для Linux, на Windows игнорируется)
find_package(Threads REQUIRED)

add_executable(media_scanner src/main.cpp)

# Линковка с потоками
target_link_libraries(media_scanner Threads::Threads)

# Добавляем путь к заголовочным файлам nlohmann (после распаковки include.zip)
target_include_directories(media_scanner PRIVATE ${json_SOURCE_DIR}/include)