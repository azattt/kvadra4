#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <getopt.h>
#include <iostream>
#include <mutex>
#include <netinet/in.h>
#include <signal.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;
using json = nlohmann::json;

// Глобальные флаги для остановки
std::atomic<bool> g_keep_running(true);

void signal_handler(int)
{
    g_keep_running = false;
}

// Определение типа мультимедиа по расширению
enum class MediaType
{
    NONE,
    IMAGE,
    AUDIO,
    VIDEO
};

MediaType get_media_type(const fs::path &path)
{
    static const std::unordered_map<std::string, MediaType> ext_map = {
        {".jpg", MediaType::IMAGE}, {".jpeg", MediaType::IMAGE}, {".png", MediaType::IMAGE},
        {".gif", MediaType::IMAGE}, {".bmp", MediaType::IMAGE},  {".mp3", MediaType::AUDIO},
        {".wav", MediaType::AUDIO}, {".ogg", MediaType::AUDIO},  {".flac", MediaType::AUDIO},
        {".mp4", MediaType::VIDEO}, {".avi", MediaType::VIDEO},  {".mkv", MediaType::VIDEO},
        {".mov", MediaType::VIDEO}, {".mpg", MediaType::VIDEO},  {".mpeg", MediaType::VIDEO}};
    auto ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    auto it = ext_map.find(ext);
    if (it != ext_map.end())
        return it->second;
    return MediaType::NONE;
}

// Сканирование каталога, возврат JSON в формате: { "images": [...], "audio": [...], "video": [...] }
json scan_directory(const fs::path &root)
{
    json result;
    result["images"] = json::array();
    result["audio"] = json::array();
    result["video"] = json::array();
    if (!fs::exists(root) || !fs::is_directory(root))
    {
        std::cerr << "Ошибка: каталог " << root << " не существует или не доступен\n";
        return result;
    }
    try
    {
        for (const auto &entry : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied))
        {
            if (fs::is_regular_file(entry.path()))
            {
                auto type = get_media_type(entry.path());
                std::string filename = entry.path().filename().string();
                switch (type)
                {
                case MediaType::IMAGE:
                    result["images"].push_back(filename);
                    break;
                case MediaType::AUDIO:
                    result["audio"].push_back(filename);
                    break;
                case MediaType::VIDEO:
                    result["video"].push_back(filename);
                    break;
                default:
                    break;
                }
            }
        }
    }
    catch (const fs::filesystem_error &e)
    {
        std::cerr << "Ошибка обхода каталога: " << e.what() << std::endl;
    }
    return result;
}

// Простой HTTP сервер, отдающий последний JSON
class HttpServer
{
  public:
    HttpServer(int port, std::shared_ptr<std::mutex> mtx, std::shared_ptr<json> shared_json)
        : port_(port), mtx_(mtx), shared_json_(shared_json), server_fd_(-1)
    {
    }

    ~HttpServer()
    {
        stop();
    }

    bool start()
    {
        struct sockaddr_in address;
        int opt = 1;
        if ((server_fd_ = socket(AF_INET, SOCK_STREAM, 0)) == 0)
        {
            std::cerr << "Ошибка создания сокета\n";
            return false;
        }
        if (setsockopt(server_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)))
        {
            std::cerr << "Ошибка setsockopt\n";
            return false;
        }
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = INADDR_ANY;
        address.sin_port = htons(port_);
        if (bind(server_fd_, (struct sockaddr *)&address, sizeof(address)) < 0)
        {
            std::cerr << "Ошибка привязки к порту " << port_ << std::endl;
            return false;
        }
        if (listen(server_fd_, 3) < 0)
        {
            std::cerr << "Ошибка listen\n";
            return false;
        }
        running_ = true;
        server_thread_ = std::thread(&HttpServer::run, this);
        return true;
    }

    void stop()
    {
        if (running_)
        {
            running_ = false;
            if (server_fd_ != -1)
            {
                shutdown(server_fd_, SHUT_RDWR);
                close(server_fd_);
            }
            if (server_thread_.joinable())
                server_thread_.join();
        }
    }

  private:
    void run()
    {
        while (running_)
        {
            struct sockaddr_in client_addr;
            socklen_t client_len = sizeof(client_addr);
            int client_fd = accept(server_fd_, (struct sockaddr *)&client_addr, &client_len);
            if (client_fd < 0)
            {
                if (running_)
                    std::cerr << "Ошибка accept\n";
                continue;
            }

            // Установить таймаут на чтение для клиентского сокета (5 секунд)
            struct timeval tv;
            tv.tv_sec = 5;
            tv.tv_usec = 0;
            setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

            char buffer[1024] = {0};
            read(client_fd, buffer, sizeof(buffer) - 1);
            // Проверяем, что запрос GET /media_files
            std::string request(buffer);
            // Строгая проверка: запрос должен начинаться с "GET /media_files"
            bool is_media_files = false;
            if (request.size() >= 17)
            {
                if (request.substr(0, 17) == "GET /media_files " || request.substr(0, 17) == "GET /media_files\r" ||
                    request.substr(0, 17) == "GET /media_files\n")
                {
                    is_media_files = true;
                }
            }
            std::string response_body;
            if (is_media_files)
            {
                std::lock_guard<std::mutex> lock(*mtx_);
                response_body = shared_json_->dump(4);
            }
            else
            {
                response_body = "Not Found";
            }
            std::ostringstream response;
            response << "HTTP/1.1 " << (is_media_files ? "200 OK" : "404 Not Found") << "\r\n"
                     << "Content-Type: application/json\r\n"
                     << "Content-Length: " << response_body.size() << "\r\n"
                     << "Connection: close\r\n\r\n"
                     << response_body;
            send(client_fd, response.str().c_str(), response.str().size(), 0);
            close(client_fd);
        }
    }

    int port_;
    std::shared_ptr<std::mutex> mtx_;
    std::shared_ptr<json> shared_json_;
    int server_fd_;
    std::thread server_thread_;
    std::atomic<bool> running_{false};
};

// Основной класс приложения
class MediaScannerApp
{
  public:
    MediaScannerApp(fs::path scan_dir, int interval_sec, int http_port = -1)
        : scan_dir_(std::move(scan_dir)), interval_(interval_sec), http_port_(http_port),
          mtx_(std::make_shared<std::mutex>()), current_json_(std::make_shared<json>())
    {
    }

    void run()
    {
        // Запускаем HTTP сервер, если порт задан
        std::unique_ptr<HttpServer> http_server;
        if (http_port_ > 0)
        {
            http_server = std::make_unique<HttpServer>(http_port_, mtx_, current_json_);
            if (!http_server->start())
            {
                std::cerr << "Не удалось запустить HTTP сервер на порту " << http_port_ << std::endl;
                return;
            }
            std::cout << "HTTP сервер запущен на http://localhost:" << http_port_ << "/media_files\n";
        }

        // Цикл сканирования
        while (g_keep_running)
        {
            auto start_time = std::chrono::steady_clock::now();
            json new_data = scan_directory(scan_dir_);
            // Обновляем общие данные (под мьютексом)
            {
                std::lock_guard<std::mutex> lock(*mtx_);
                *current_json_ = new_data;
            }
            // Если HTTP не используется, записываем в файл
            if (http_port_ <= 0)
            {
                fs::path home = getenv("HOME");
                fs::path output_file = home / ".media_files";
                std::ofstream ofs(output_file);
                if (ofs.is_open())
                {
                    ofs << current_json_->dump(4);
                    std::cout << "Записано в " << output_file << std::endl;
                }
                else
                {
                    std::cerr << "Не удалось записать в " << output_file << std::endl;
                }
            }
            auto elapsed = std::chrono::steady_clock::now() - start_time;
            auto sleep_time = std::chrono::seconds(interval_) - elapsed;
            if (sleep_time > std::chrono::seconds(0))
            {
                std::this_thread::sleep_for(sleep_time);
            }
        }
        // При остановке сервер закроется в деструкторе
    }

  private:
    fs::path scan_dir_;
    int interval_;
    int http_port_;
    std::shared_ptr<std::mutex> mtx_;
    std::shared_ptr<json> current_json_;
};

void print_usage(const char *prog)
{
    std::cout << "Использование: " << prog << " [опции]\n"
              << "Опции:\n"
              << "  -d, --dir <путь>       сканируемый каталог (по умолчанию $HOME)\n"
              << "  -i, --interval <сек>   интервал сканирования в секундах (по умолчанию 60)\n"
              << "  -p, --port <номер>     порт HTTP сервера (опционально, тогда файл не пишется)\n"
              << "  -h, --help             показать помощь\n";
}

int main(int argc, char *argv[])
{
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    // Значения по умолчанию
    fs::path scan_dir = getenv("HOME");
    int interval = 60;
    int http_port = -1;

    static struct option long_options[] = {{"dir", required_argument, 0, 'd'},
                                           {"interval", required_argument, 0, 'i'},
                                           {"port", required_argument, 0, 'p'},
                                           {"help", no_argument, 0, 'h'},
                                           {0, 0, 0, 0}};
    int opt;
    while ((opt = getopt_long(argc, argv, "d:i:p:h", long_options, nullptr)) != -1)
    {
        switch (opt)
        {
        case 'd':
            scan_dir = optarg;
            break;
        case 'i':
            interval = std::stoi(optarg);
            if (interval < 1)
                interval = 1;
            break;
        case 'p':
            http_port = std::stoi(optarg);
            if (http_port < 1 || http_port > 65535)
                http_port = 1234;
            break;
        case 'h':
            print_usage(argv[0]);
            return 0;
        default:
            print_usage(argv[0]);
            return 1;
        }
    }

    if (interval <= 0)
        interval = 60;

    std::cout << "Сканирование каталога: " << scan_dir << "\n"
              << "Интервал: " << interval << " секунд\n";
    if (http_port > 0)
        std::cout << "HTTP сервер включён на порту " << http_port << ", запись в файл отключена\n";
    else
        std::cout << "Результат будет сохранён в ~/.media_files\n";

    MediaScannerApp app(scan_dir, interval, http_port);
    app.run();
    std::cout << "Завершение работы.\n";
    return 0;
}