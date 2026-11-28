#pragma once
#include <thread>
#include <atomic>
#include <queue>
#include <vector>
#include <algorithm>
#include "common/thread_safe_queue.hpp"
#include "common/protocol.hpp"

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
struct Preset {
    int width;
    int height;
    int bitrate_kbps_min;
    int bitrate_kbps_max;
};

inline const std::vector<Preset> kPresets = {
    {1920, 1080, 2200, 5000},
    {1280, 720,  550, 2200},
    { 640, 360,  140,  550},
    { 320, 180,   35,  140},
};

// Стартовый пресет по умолчанию. Индекс 1 = 720p: старт с FullHD слишком
// тяжёл для слабых устройств (например, Amlogic), поэтому даже если камера отдаёт
// 1080p, начинаем с 720p. Адаптация поднимет пресет выше (до FullHD),
// если сеть и CPU позволят — верхняя граница по-прежнему ограничена
// min_preset_index() (для 1080p-камеры это 0).
// Клампится снизу значением min_preset_idx_for_input_: если камера
// не умеет 720p, старт будет с наивысшего из доступных.
constexpr int kDefaultStartPresetIndex = 1;

class Encoder {
public:
    Encoder(int width, int height, int bitrate_kbps, int fps, int start_preset_idx,
            int min_preset_idx_from_config,
            ThreadSafeQueue<AVFrame*>& input_queue,
            ThreadSafeQueue<AVPacket*>& output_queue,
            bool force_global_header = false);
    ~Encoder();

    bool start();
    void stop();
    void join();

    // Установка целевого битрейта в Кбит/с. Значение ограничивается диапазоном
    // текущего пресета. Применяется потоком энкодера между кадрами (см. run()).
    void set_bitrate_kbps(int kbps);
    int current_bitrate_kbps() const { return current_bitrate_kbps_.load(); }
    int current_preset_index() const { return current_preset_idx_.load(); }

    // Минимально допустимый индекс пресета (наивысшее качество). Объединяет
    // два ограничения: камеру (защита от апскейла, min_preset_idx_for_input_)
    // и пользовательский потолок из конфига (MIN_PRESET_INDEX).
    // Адаптация не должна подниматься выше (то есть на меньший индекс) этого значения.
    int min_preset_index() const {
        return std::max(min_preset_idx_for_input_, min_preset_idx_from_config_);
    }

    // Тип кодека, которым энкодер кодирует поток. Определяется при первом
    // открытии кодека (см. openCodec()) и не меняется в течение жизни объекта.
    // Используется Sender'ом для заполнения codec в заголовке фрагмента.
    StreamCodec stream_codec() const { return stream_codec_; }

    // Внутренний контекст кодека. Используется Recorder'ом для копирования
    // параметров кодека через avcodec_parameters_from_context().
    AVCodecContext* codec_context() const { return codec_ctx_; }

    // Установка целевого пресета. Применяется потоком энкодера между кадрами:
    // кодек пересоздаётся с новым разрешением, следующий кадр форсируется
    // как keyframe, битрейт сбрасывается в границу нового пресета.
    // Значение idx ограничивается допустимым диапазоном (в том числе снизу —
    // нельзя переключиться на пресет, требующий апскейла или превышающий
    // пользовательский потолок качества).
    void set_preset(int idx);

private:
    void run();

    // Пытается открыть конкретный энкодер по имени. Возвращает true при успехе,
    // заполняет codec_ctx_ и stream_codec_. Используется openCodec() для
    // перебора кандидатов (libx264 → h264_v4l2m2m → libvpx-vp9).
    bool tryOpenEncoder(const char* name, StreamCodec type);

    // Вспомогательная: (пере)создать codec_ctx_ с текущими width_/height_/fps_/битрейтом.
    // Используется и в start(), и при смене пресета в run().
    // При первом вызове перебирает доступные энкодеры (см. tryOpenEncoder),
    // при последующих — переоткрывает уже выбранный.
    bool openCodec();

    // Применяет параметры rate control (bit_rate, rc_max_rate, gop_size)
    // для заданного битрейта в битах/с. Используется при первом открытии
    // кодека и при изменении битрейта на лету.
    void applyRateControl(int64_t br);

    // Размер кадров на входе (от камеры) — фиксирован на всё время работы.
    // Ширина/высота кодера (width_/height_) может меняться при смене пресета.
    int input_width_, input_height_;

    int width_, height_, bitrate_kbps_, fps_;
    ThreadSafeQueue<AVFrame*>& in_queue_;
    ThreadSafeQueue<AVPacket*>& out_queue_;
    std::atomic<bool> running_;
    std::thread thread_;
    AVCodecContext* codec_ctx_ = nullptr;

    // Выбранный энкодер фиксируется при первом успешном openCodec()
    // и переиспользуется при смене пресета — кодек не меняется на лету.
    const char* selected_encoder_name_ = nullptr;
    StreamCodec stream_codec_ = StreamCodec::UNKNOWN;

    // Для динамической конвертации
    SwsContext* sws_ctx_ = nullptr;
    AVFrame* converted_frame_ = nullptr;
    int last_src_format_ = -1;   // запоминаем формат, для которого создан sws_ctx
    uint32_t encode_frame_counter_ = 0;

    // Текущий битрейт и целевой битрейт (для адаптации).
    std::atomic<int> current_bitrate_kbps_{0};
    std::atomic<int> target_bitrate_kbps_{0};

    // Текущий и целевой пресет. target_preset_idx_ < 0 означает «нет запроса на смену».
    std::atomic<int> current_preset_idx_{0};
    std::atomic<int> target_preset_idx_{-1};

    // Минимальный (то есть самый качественный) индекс пресета, который
    // не требует апскейла относительно фактического разрешения камеры
    // (input_width_/input_height_). set_preset() клампится этим значением,
    // и начальный current_preset_idx_ тоже (снизу, вместе с kDefaultStartPresetIndex).
    // Вычисляется в конструкторе.
    int min_preset_idx_for_input_ = 0;

    // Пользовательский потолок качества из конфига (MIN_PRESET_INDEX).
    // Выше этого индекса (то есть с лучшим качеством) адаптация не поднимается,
    // даже если камера и сеть позволяют. 0 = без ограничений (FullHD).
    int min_preset_idx_from_config_ = 0;
    bool force_global_header_ = false;
};