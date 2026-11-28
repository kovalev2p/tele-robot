#pragma once
#include <thread>
#include <atomic>
#include <string>
#include "common/thread_safe_queue.hpp"
#include "common/protocol.hpp"

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
}

// Записывает закодированные AVPacket'ы в MKV-файл через libavformat.
// Получает пакеты из входной очереди, мультиплексирует и пишет на диск.
// Поток записи работает между start() и stop(): start() создаёт файл
// с именем recording_YYYYMMDD_HHMMSS.mkv, stop() пишет trailer и закрывает.
class Recorder {
public:
    Recorder(const std::string& dir_path, StreamCodec codec,
             int width, int height, int fps, int bitrate_kbps,
             ThreadSafeQueue<AVPacket*>& input_queue);
    ~Recorder();

    // Создаёт директорию (если нужно), открывает MKV muxer и запускает поток.
    // Возвращает false при ошибке открытия файла/кодека.
    bool start();

    // Останавливает поток, пишет trailer, закрывает файл.
    void stop();
    void join();

    // Фактический путь к файлу записи (заполняется при start()).
    std::string file_path() const { return file_path_; }

private:
    void run();

    // Резолвит путь: если dir_path_ начинается с '/' — абсолютный,
    // иначе — относительно директории бинаря (/proc/self/exe → parent).
    // Создаёт директорию через std::filesystem::create_directories.
    // Возвращает полный путь к файлу или пустую строку при ошибке.
    std::string resolveAndCreateDir();

    std::string dir_path_;
    StreamCodec codec_;
    int width_, height_, fps_, bitrate_kbps_;
    ThreadSafeQueue<AVPacket*>& in_queue_;

    std::atomic<bool> running_{false};
    std::thread thread_;

    AVFormatContext* fmt_ctx_ = nullptr;
    AVStream* video_stream_ = nullptr;
    std::string file_path_;
    uint32_t write_frame_counter_ = 0;
};