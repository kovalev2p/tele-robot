#pragma once
#include <thread>
#include <atomic>
#include <queue>
#include <vector>
#include "common/thread_safe_queue.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libswscale/swscale.h>
#include <libavutil/opt.h>
}

// Пресеты разрешения и диапазонов битрейта.
// Верхняя граница одного пресета стыкуется с нижней границей предыдущего,
// чтобы при переключении разрешения битрейт не менялся скачком.
// Диапазоны рассчитаны из BPP ∈ [0.02, 0.08] при fps=30.
// Пока используется только пресет 0; переключение — следующая итерация.
struct Preset {
    int width;
    int height;
    int bitrate_kbps_min;
    int bitrate_kbps_max;
};

inline const std::vector<Preset> kPresets = {
    {1280, 720,  550, 2200},
    { 640, 360,  140,  550},
    { 320, 180,   35,  140},
};

class Encoder {
public:
    Encoder(int width, int height, int bitrate_kbps, int fps,
            ThreadSafeQueue<AVFrame*>& input_queue,
            ThreadSafeQueue<AVPacket*>& output_queue);
    ~Encoder();

    bool start();
    void stop();
    void join();

    // Установка целевого битрейта в Кбит/с. Значение ограничивается диапазоном
    // текущего пресета. Применяется потоком энкодера между кадрами (см. run()).
    void set_bitrate_kbps(int kbps);
    int current_bitrate_kbps() const { return current_bitrate_kbps_.load(); }
    int current_preset_index() const { return current_preset_idx_; }

private:
    void run();

    int width_, height_, bitrate_kbps_, fps_;
    ThreadSafeQueue<AVFrame*>& in_queue_;
    ThreadSafeQueue<AVPacket*>& out_queue_;
    std::atomic<bool> running_;
    std::thread thread_;
    AVCodecContext* codec_ctx_ = nullptr;

    // Для динамической конвертации
    SwsContext* sws_ctx_ = nullptr;
    AVFrame* converted_frame_ = nullptr;
    int last_src_format_ = -1;   // запоминаем формат, для которого создан sws_ctx
    uint32_t encode_frame_counter_ = 0;

    // Текущий битрейт и целевой битрейт (для адаптации).
    std::atomic<int> current_bitrate_kbps_{0};
    std::atomic<int> target_bitrate_kbps_{0};
    int current_preset_idx_ = 0;
};
