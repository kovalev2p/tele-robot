#pragma once
#include <thread>
#include <atomic>
#include <string>
#include <memory>
#include <queue>
#include "common/thread_safe_queue.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavdevice/avdevice.h>
#include <libavutil/avutil.h>
#include <libswscale/swscale.h>
}

// Параметры выбора формата камеры (MJPEG vs YUYV).
// Длительность измерения fps при выборе формата, в секундах.
constexpr float CAPTURE_FPS_MEASURE_SECONDS = 1.5;
// Минимальный fps, ниже которого пробуем альтернативный формат.
constexpr double CAPTURE_FPS_ACCEPTABLE_MIN = 20.0;
// Формат по умолчанию: true = MJPEG, false = YUYV.
// Если fps этого формата < CAPTURE_FPS_ACCEPTABLE_MIN, пробуем альтернативный
// и оставляем тот, у которого fps выше.
constexpr bool CAPTURE_DEFAULT_MJPEG = true;

class Capture {
public:
    Capture(const std::string& device, int width, int height, int fps,
            ThreadSafeQueue<AVFrame*>& output_queue,
            ThreadSafeQueue<AVFrame*>* record_queue = nullptr);
    ~Capture();

    bool start();
    void stop();
    void join();

    // Фактическое разрешение, с которым удалось открыть камеру.
    // Может отличаться от запрошенного в конструкторе (см. start()).
    int width() const { return width_; }
    int height() const { return height_; }

private:
    void run();

    // Открывает устройство с указанным input_format, перебирая разрешения
    // из внутреннего списка кандидатов. Возвращает контекст или nullptr.
    AVFormatContext* openDeviceWithFallback(const std::string& input_fmt,
                                            int& out_w, int& out_h, int& out_video_idx);

    // Измеряет fps, читая пакеты из уже открытого контекста в течение seconds.
    // Пакеты не декодируются и не отдаются в очередь — только счётчик.
    double measureFps(AVFormatContext* ctx, int video_idx, float seconds);

    std::string device_;
    int width_, height_, fps_;
    ThreadSafeQueue<AVFrame*>& out_queue_;
    // Опциональная вторая очередь для записи (клонирование AVFrame).
    // Если nullptr — клонирование не выполняется.
    ThreadSafeQueue<AVFrame*>* record_queue_;
    std::atomic<bool> running_;
    std::thread thread_;
    AVFormatContext* fmt_ctx_ = nullptr;
    AVCodecContext* codec_ctx_ = nullptr;
    int video_stream_index_ = -1;
    uint32_t capture_frame_counter_ = 0;
};