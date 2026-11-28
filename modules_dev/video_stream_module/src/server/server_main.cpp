#include "common/logger.hpp"
#include "server/capture.hpp"
#include "server/encoder.hpp"
#include "server/sender.hpp"
#include "server/recorder.hpp"
#include "server/stats_receiver.hpp"
#include "config/config_loader.hpp"
#include <signal.h>
#include <atomic>
#include <iostream>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <memory>

std::atomic<bool> g_running(true);

void signalHandler(int sig) {
    if (sig == SIGINT || sig == SIGTERM) {
        LOG_INFO("Received signal, shutting down...");
        g_running = false;
    }
}

int main(int argc, char** argv) {
    signal(SIGINT, signalHandler);
    signal(SIGTERM, signalHandler);

    Logger::instance().setLevel(LOG_LEVEL);
    Logger::instance().setFile("server.log");

    ServerConfig cfg;
    try {
        cfg = load_server_config("server.conf");
    } catch (const std::exception& e) {
        LOG_ERROR("Failed to load config: " + std::string(e.what()));
        return 1;
    }

    // Камера всегда открывается на максимальном разрешении (kPresets[0]),
    // а кодирование потом регулируется пресетами.
    int req_width = kPresets[0].width;
    int req_height = kPresets[0].height;

    int start_preset = cfg.start_preset_index;
    if (start_preset < 0 || start_preset >= (int)kPresets.size()) {
        LOG_WARN("Invalid START_PRESET_INDEX " + std::to_string(start_preset) + ", using 1 (720p)");
        start_preset = 1;
    }
    int min_preset = cfg.min_preset_index;
    if (min_preset < 0 || min_preset >= (int)kPresets.size()) {
        LOG_WARN("Invalid MIN_PRESET_INDEX " + std::to_string(min_preset) + ", using 0 (1080p)");
        min_preset = 0;
    }

    // Валидация пресета для записи
    int record_preset = cfg.record_preset_index;
    bool record_enabled = !cfg.record_path.empty();
    if (record_enabled) {
        if (record_preset < 0 || record_preset >= (int)kPresets.size()) {
            LOG_WARN("Invalid RECORD_PRESET_INDEX " + std::to_string(record_preset) + ", using 1 (720p)");
            record_preset = 1;
        }
    }

    int start_bitrate = kPresets[start_preset].bitrate_kbps_max;

    // Очереди
    ThreadSafeQueue<AVFrame*> raw_queue(10);
    ThreadSafeQueue<AVPacket*> encoded_queue(20);
    // Очереди для записи: создаём всегда, если фича включена.
    // Когда Recorder не активен, очереди переполняются и deleter дропает элементы.
    std::unique_ptr<ThreadSafeQueue<AVFrame*>> record_raw_queue;
    std::unique_ptr<ThreadSafeQueue<AVPacket*>> record_encoded_queue;
    if (record_enabled) {
        record_raw_queue = std::make_unique<ThreadSafeQueue<AVFrame*>>(10);
        record_encoded_queue = std::make_unique<ThreadSafeQueue<AVPacket*>>(20);
    }

    // Освобождать элементы при выбросе из-за переполнения, иначе утечка
    // AVFrame/AVPacket на каждый выброшенный указатель.
    raw_queue.set_deleter([](AVFrame* f) { av_frame_free(&f); });
    encoded_queue.set_deleter([](AVPacket* p) { av_packet_free(&p); });
    if (record_enabled) {
        record_raw_queue->set_deleter([](AVFrame* f) { av_frame_free(&f); });
        record_encoded_queue->set_deleter([](AVPacket* p) { av_packet_free(&p); });
    }

    // Capture создаём и запускаем первым: он может подобрать другое разрешение,
    // если заданное не поддерживается камерой. Encoder должен быть создан
    // с фактическим разрешением — оно используется в sws_scale.
    Capture capture(cfg.device, req_width, req_height, cfg.camera_fps, raw_queue,
                    record_enabled ? record_raw_queue.get() : nullptr);
    if (!capture.start()) {
        LOG_ERROR("Failed to start capture");
        return 1;
    }

    int actual_w = capture.width();
    int actual_h = capture.height();
    if (actual_w != req_width || actual_h != req_height) {
        LOG_INFO("Camera resolution differs from requested: using " +
                 std::to_string(actual_w) + "x" + std::to_string(actual_h));
    }

    Encoder encoder(actual_w, actual_h, start_bitrate, cfg.camera_fps, start_preset,
                    min_preset, raw_queue, encoded_queue);
    Sender sender(cfg.client_ip, cfg.client_video_port, encoded_queue);
    StatsReceiver stats_receiver(cfg.server_stats_port);

    if (!encoder.start()) {
        LOG_ERROR("Failed to start encoder");
        return 1;
    }

    // Сообщаем Sender'у, каким кодеком кодирует Encoder. Вызываем между
    // Encoder::start() (кодек уже выбран) и Sender::start() (ещё не начал
    // читать очередь), чтобы не было гонки за stream_codec_.
    sender.set_stream_codec(encoder.stream_codec());

    if (!sender.start()) {
        LOG_ERROR("Failed to start sender");
        return 1;
    }
    if (!stats_receiver.start()) {
        LOG_ERROR("Failed to start stats receiver");
        return 1;
    }

    LOG_INFO("Server started. Press Ctrl+C to stop.");
    if (record_enabled) {
        LOG_INFO("Recording enabled: path=" + cfg.record_path +
                 ", preset=" + std::to_string(record_preset) +
                 " (" + std::to_string(kPresets[record_preset].width) + "x" +
                 std::to_string(kPresets[record_preset].height) + ")");
    }

    // ---- Адаптация битрейта и пресета ----
    // Шаги эскалируются при подряд идущих изменениях в одну сторону:
    //   1-й шаг вниз — -20% от текущего, далее -40%, -80%, до пола -90%
    //   1-й шаг вверх — +10%, далее +20%, +40%, до потолка +50%
    //   числа и потолки определяются формулами: `double frac = std::min(0.`…
    // Гистерезис: между изменениями одного направления — минимум 2 сек,
    // апстрим дополнительно ждёт 5 сек тишины после последних потерь.
    // Мёртвая зона (0.5..2% потерь): счётчики эскалации затухают на 1,
    // но не сбрасываются, чтобы не терять инерцию на коротких паузах.
    // Смена направления сбрасывает счётчик встречного направления.
    //
    // Логика пресета: порог количества итераций до смены делится на
    // 2^consecutive_preset_*, то есть первая смена — через BASE итераций,
    // вторая — через BASE/2, третья и далее — через max(1..2, BASE/4).
    // Смена пресета сбрасывает эскалацию шагов битрейта (параметры кодека
    // другие, статистика потерь копится заново), но НЕ сбрасывает
    // consecutive_preset_* — если продолжаем падать, следующая смена
    // должна быть быстрее.

    Preset preset = kPresets[encoder.current_preset_index()];
    // Берём реальный битрейт из энкодера, а не исходный аргумент:
    // Encoder мог склампить его под фактический пресет (актуально, когда
    // камера не поддерживает 1080p и стартовый пресет ниже FullHD).
    int current_kbps = encoder.current_bitrate_kbps();
    auto last_adapt     = std::chrono::steady_clock::now();
    auto last_change    = std::chrono::steady_clock::now();
    auto last_loss_seen = std::chrono::steady_clock::now();

    int at_floor_count = 0;   // итераций подряд: битрейт на нижней границе + потери
    int at_ceiling_count = 0; // итераций подряд: битрейт на верхней границе + нет потерь
    int iters_since_preset_change = 1000; // большое значение — cooldown неактивен на старте

    // Счётчики эскалации шагов. Инкремент — при каждом фактическом изменении
    // в соответствующую сторону; сброс — при смене направления.
    int consecutive_down = 0;
    int consecutive_up   = 0;
    int consecutive_preset_down = 0;
    int consecutive_preset_up   = 0;

    // Экспоненциальный множитель шага: 2^n, ограничен max_exp.
    auto esc = [](int n, int max_exp) {
        if (n > max_exp) n = max_exp;
        return 1 << n;
    };

    // Базовые пороги пресетов (до деления на esc). Прежние значения:
    // PRESET_DOWN_ITERS = 5, PRESET_UP_ITERS = 8. После эскалации:
    // первая смена — те же 5 и 8 итераций (обратная совместимость по
    // ощущениям), вторая — 2 и 4, третья и далее — 1 и 2.
    constexpr int PRESET_DOWN_ITERS_BASE = 5;
    constexpr int PRESET_UP_ITERS_BASE   = 8;
    constexpr int PRESET_COOLDOWN_ITERS  = 5;  // ~10 сек после смены

    LOG_INFO("Adaptation enabled: preset " + std::to_string(encoder.current_preset_index()) +
             " (" + std::to_string(preset.width) + "x" + std::to_string(preset.height) + "), " +
             "bitrate range " + std::to_string(preset.bitrate_kbps_min) + ".." +
             std::to_string(preset.bitrate_kbps_max) + " kbps, current " +
             std::to_string(current_kbps));

    // ---- Запись видео ----
    // Encoder #2 и Recorder создаются динамически при старте записи.
    // Когда запись не активна — record_raw_queue переполняется и deleter дропает
    // AVFrame'ы (минимальный оверхед).
    std::unique_ptr<Encoder> record_encoder;
    std::unique_ptr<Recorder> recorder;
    bool is_recording = false;
    int low_loss_streak = 0;

    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        // итерации смены пресета по 2 секунды
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_adapt).count() < 2000) continue;
        last_adapt = now;
        iters_since_preset_change++;

        uint32_t lost = 0, recv = 0;
        stats_receiver.takeStats(lost, recv);
        uint32_t total = lost + recv;

        // Если за интервал ни один кадр не дошёл — считаем это полной потерей,
        // чтобы сервер продолжал снижать качество, а не пропускал итерации.
        // Это может означать и «клиент не присылает отчёты» (например, ещё не стартовал),
        // и «присылает 0/0» (например, кадры не собираются из-за ошибки декодирования
        // после смены пресета). В обоих случаях снижение — разумная реакция.
        double loss_pct;
        if (total == 0) {
            loss_pct = 100.0;
            if (ENABLE_DEBUG_LOG_PERIODIC_STATS) {
                LOG_DEBUG("No client stats this interval — treating as 100% loss");
            }
        } else {
            loss_pct = 100.0 * lost / total;
        }

        // --- Логика активации записи ---
        if (record_enabled) {
            if (!is_recording && loss_pct > 90.0) {
                // Старт записи: создаём Encoder #2 и Recorder
                int record_bitrate = kPresets[record_preset].bitrate_kbps_max;
                record_encoder = std::make_unique<Encoder>(
                    actual_w, actual_h, record_bitrate, cfg.camera_fps,
                    record_preset, record_preset,  // min_preset = record_preset (фиксированный)
                    *record_raw_queue, *record_encoded_queue);

                if (record_encoder->start()) {
                    StreamCodec rec_codec = record_encoder->stream_codec();
                    int rec_w = kPresets[record_encoder->current_preset_index()].width;
                    int rec_h = kPresets[record_encoder->current_preset_index()].height;
                    int rec_br = kPresets[record_encoder->current_preset_index()].bitrate_kbps_max;

                    recorder = std::make_unique<Recorder>(
                        cfg.record_path, rec_codec, rec_w, rec_h,
                        cfg.camera_fps, rec_br, *record_encoded_queue);

                    if (recorder->start()) {
                        is_recording = true;
                        low_loss_streak = 0;
                        LOG_INFO("Recording started: " + recorder->file_path() +
                            " (" + std::to_string(kPresets[record_encoder->current_preset_index()].width) + "x" +
                            std::to_string(kPresets[record_encoder->current_preset_index()].height) + ")" +
                            ", loss=" + std::to_string(static_cast<int>(loss_pct)) + "%");
                    } else {
                        LOG_ERROR("Failed to start recorder");
                        record_encoder->stop();
                        record_encoder->join();
                        record_encoder.reset();
                    }
                } else {
                    LOG_ERROR("Failed to start record encoder");
                    record_encoder.reset();
                }
            }

            if (is_recording) {
                if (loss_pct < 50.0) {
                    low_loss_streak++;
                } else {
                    low_loss_streak = 0;
                }

                if (low_loss_streak >= 3) {
                    // Остановка записи: сначала Recorder (trailer), потом Encoder #2
                    LOG_INFO("Recording stopped: " + std::to_string(low_loss_streak) +
                             " consecutive intervals with loss < 50%");
                    recorder->stop();
                    recorder->join();
                    record_encoder->stop();
                    record_encoder->join();
                    recorder.reset();
                    record_encoder.reset();
                    is_recording = false;
                    low_loss_streak = 0;
                }
            }
        }

        // Обновляем локальную копию пресета — encoder мог применить смену
        // с прошлой итерации.
        preset = kPresets[encoder.current_preset_index()];

        // --- Логика смены пресета ---
        bool preset_switched = false;

        if (loss_pct > 2.0 && current_kbps <= preset.bitrate_kbps_min) {
            at_floor_count++;
            at_ceiling_count = 0;
        } else if (loss_pct < 0.5 && current_kbps >= preset.bitrate_kbps_max) {
            at_ceiling_count++;
            at_floor_count = 0;
        } else {
            at_floor_count = 0;
            at_ceiling_count = 0;
        }

        if (iters_since_preset_change >= PRESET_COOLDOWN_ITERS) {
            // Пороги делятся на 2^n: первая смена — через BASE, вторая — через
            // BASE/2, третья и далее — через BASE/4 (с минимумами 1 и 2, чтобы
            // не дёргать пресет каждую итерацию).
            int thr_down = std::max(1, PRESET_DOWN_ITERS_BASE / esc(consecutive_preset_down, 2));
            int thr_up   = std::max(2, PRESET_UP_ITERS_BASE   / esc(consecutive_preset_up,   2));

            if (at_floor_count >= thr_down) {
                int new_idx = encoder.current_preset_index() + 1;
                if (new_idx < (int)kPresets.size()) {
                    LOG_INFO("Preset down: " + std::to_string(encoder.current_preset_index()) +
                             " -> " + std::to_string(new_idx) +
                             " (" + std::to_string(kPresets[new_idx].width) + "x" +
                             std::to_string(kPresets[new_idx].height) + ", loss " +
                             std::to_string(static_cast<int>(loss_pct)) + "%, thr " +
                             std::to_string(thr_down) + ")");
                    encoder.set_preset(new_idx);
                    current_kbps = kPresets[new_idx].bitrate_kbps_max;
                    at_floor_count = 0;
                    at_ceiling_count = 0;
                    iters_since_preset_change = 0;
                    consecutive_preset_down++;
                    consecutive_preset_up = 0;
                    preset_switched = true;
                } else {
                    at_floor_count = 0;  // ниже некуда, сбрасываем счётчик
                }
            } else if (at_ceiling_count >= thr_up) {
                int new_idx = encoder.current_preset_index() - 1;
                // Не поднимаемся выше min_preset_index() — иначе получим апскейл
                // или превысим пользовательский потолок качества.
                if (new_idx >= encoder.min_preset_index()) {
                    LOG_INFO("Preset up: " + std::to_string(encoder.current_preset_index()) +
                             " -> " + std::to_string(new_idx) +
                             " (" + std::to_string(kPresets[new_idx].width) + "x" +
                             std::to_string(kPresets[new_idx].height) + ", thr " +
                             std::to_string(thr_up) + ")");
                    encoder.set_preset(new_idx);
                    current_kbps = kPresets[new_idx].bitrate_kbps_min;
                    at_floor_count = 0;
                    at_ceiling_count = 0;
                    iters_since_preset_change = 0;
                    consecutive_preset_up++;
                    consecutive_preset_down = 0;
                    preset_switched = true;
                } else {
                    at_ceiling_count = 0;  // выше некуда (апскейл или потолок из конфига)
                }
            }
        }

        if (preset_switched) {
            // Параметры кодека изменились — эскалация шагов битрейта
            // начинается заново. Счётчики пресетов не трогаем: если
            // продолжаем падать/расти, следующая смена должна быть быстрее.
            consecutive_down = 0;
            consecutive_up = 0;
            continue;  // не трогаем битрейт на этой итерации
        }

        // --- Адаптация битрейта внутри пресета ---
        if (loss_pct > 2.0) {
            consecutive_up = 0;
            last_loss_seen = now;
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_change).count() < 2000) continue;
            
            // формула биекции. Пояснение рядом с "Шаги эскалируются при подряд"
            int step = esc(consecutive_down, 3);            // 1,2,4,8
            double frac = std::min(0.9, 0.20 * step);       // 0.20,0.40,0.80,0.90
            int new_kbps = static_cast<int>(current_kbps * (1.0 - frac));
            if (new_kbps < preset.bitrate_kbps_min) new_kbps = preset.bitrate_kbps_min;

            if (new_kbps != current_kbps) {
                LOG_INFO("Bitrate down: " + std::to_string(current_kbps) + " -> " +
                         std::to_string(new_kbps) + " kbps (loss " +
                         std::to_string(static_cast<int>(loss_pct)) + "%, step x" +
                         std::to_string(step) + ")");
                encoder.set_bitrate_kbps(new_kbps);
                current_kbps = new_kbps;
                last_change = now;
                consecutive_down++;
            }
        } else if (loss_pct > 0.5) {
            // Мёртвая зона: мягкое затухание счётчиков, чтобы не терять инерцию
            // при кратковременной стабилизации, но и не держать её вечно.
            if (consecutive_down > 0) consecutive_down--;
            if (consecutive_up > 0) consecutive_up--;
            last_loss_seen = now;
        } else {
            consecutive_down = 0;
            // Потерь почти нет: если давно тишина — повышаем
            if (std::chrono::duration_cast<std::chrono::seconds>(now - last_loss_seen).count() >= 5 &&
                std::chrono::duration_cast<std::chrono::milliseconds>(now - last_change).count() >= 2000) {
                
                // формула биекции. Пояснение рядом с "Шаги эскалируются при подряд"
                int step = esc(consecutive_up, 3);          // 1,2,4,8
                double frac = std::min(0.5, 0.10 * step);   // 0.10,0.20,0.40,0.50
                int new_kbps = static_cast<int>(current_kbps * (1.0 + frac));
                if (new_kbps > preset.bitrate_kbps_max) new_kbps = preset.bitrate_kbps_max;

                if (new_kbps != current_kbps) {
                    LOG_INFO("Bitrate up: " + std::to_string(current_kbps) + " -> " +
                             std::to_string(new_kbps) + " kbps, step x" +
                             std::to_string(step));
                    encoder.set_bitrate_kbps(new_kbps);
                    current_kbps = new_kbps;
                    last_change = now;
                    consecutive_up++;
                }
            }
        }
    }

    LOG_INFO("Stopping components...");

    // Если запись активна при выходе — останавливаем штатно (trailer в MKV)
    if (is_recording) {
        LOG_INFO("Stopping active recording...");
        recorder->stop();
        record_encoder->stop();
        recorder->join();
        record_encoder->join();
        recorder.reset();
        record_encoder.reset();
    }

    capture.stop();
    encoder.stop();
    sender.stop();
    stats_receiver.stop();
    capture.join();
    encoder.join();
    sender.join();
    stats_receiver.join();

    LOG_INFO("Server stopped.");
    return 0;
}