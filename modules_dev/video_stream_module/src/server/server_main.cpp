#include "common/logger.hpp"
#include "server/capture.hpp"
#include "server/encoder.hpp"
#include "server/sender.hpp"
#include "server/stats_receiver.hpp"
#include <signal.h>
#include <atomic>
#include <iostream>
#include <chrono>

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

    // Параметры сервера
    std::string device = "/dev/video0";
    int width = 1280;        // запрошенное разрешение (пресет 0)
    int height = 720;
    int fps = 30;
    int bitrate_kbps = 1500; // 1.5 Мбит/с (в диапазоне пресета 0)
    std::string dest_ip = "127.0.0.1";
    int dest_port = 12345;
    int stats_port = 12346;  // UDP-порт для приёма статистики от клиента

    // Очереди
    ThreadSafeQueue<AVFrame*> raw_queue(10);
    ThreadSafeQueue<AVPacket*> encoded_queue(20);

    // Capture создаём и запускаем первым: он может подобрать другое разрешение,
    // если заданное не поддерживается камерой. Encoder должен быть создан
    // с фактическим разрешением — оно используется в sws_scale.
    Capture capture(device, width, height, fps, raw_queue);
    if (!capture.start()) {
        LOG_ERROR("Failed to start capture");
        return 1;
    }

    int actual_w = capture.width();
    int actual_h = capture.height();
    if (actual_w != width || actual_h != height) {
        LOG_INFO("Camera resolution differs from requested: using " +
                 std::to_string(actual_w) + "x" + std::to_string(actual_h));
    }

    Encoder encoder(actual_w, actual_h, bitrate_kbps, fps, raw_queue, encoded_queue);
    Sender sender(dest_ip, dest_port, encoded_queue);
    StatsReceiver stats_receiver(stats_port);

    if (!encoder.start()) {
        LOG_ERROR("Failed to start encoder");
        return 1;
    }
    if (!sender.start()) {
        LOG_ERROR("Failed to start sender");
        return 1;
    }
    if (!stats_receiver.start()) {
        LOG_ERROR("Failed to start stats receiver");
        return 1;
    }

    LOG_INFO("Server started. Press Ctrl+C to stop.");

    // ---- Адаптация битрейта (пока только в пределах пресета 0) ----
    // Логика: раз в 2 секунды читаем накопленную статистику потерь от клиента.
    //   loss > 2%    → снижаем битрейт в 1.5 раза (не чаще раза в 2 сек)
    //   0.5..2%      → мёртвая зона, ничего не делаем
    //   loss < 0.5%  → если потерь нет уже 5 сек, повышаем на 10%
    const Preset& preset = kPresets[encoder.current_preset_index()];
    int current_kbps = bitrate_kbps;
    auto last_adapt     = std::chrono::steady_clock::now();
    auto last_change    = std::chrono::steady_clock::now();
    auto last_loss_seen = std::chrono::steady_clock::now();

    LOG_INFO("Bitrate adaptation enabled: range " +
             std::to_string(preset.bitrate_kbps_min) + ".." +
             std::to_string(preset.bitrate_kbps_max) + " kbps, current " +
             std::to_string(current_kbps));

    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_adapt).count() < 2000) continue;
        last_adapt = now;

        uint32_t lost = 0, recv = 0;
        stats_receiver.takeStats(lost, recv);
        uint32_t total = lost + recv;
        if (total == 0) continue;  // нет данных — не можем судить

        double loss_pct = 100.0 * lost / total;

        if (loss_pct > 2.0) {
            last_loss_seen = now;
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_change).count() < 2000) continue;
            int new_kbps = current_kbps * 2 / 3;
            if (new_kbps < preset.bitrate_kbps_min) new_kbps = preset.bitrate_kbps_min;
            if (new_kbps != current_kbps) {
                LOG_INFO("Bitrate down: " + std::to_string(current_kbps) + " -> " +
                         std::to_string(new_kbps) + " kbps (loss " +
                         std::to_string(static_cast<int>(loss_pct)) + "%)");
                encoder.set_bitrate_kbps(new_kbps);
                current_kbps = new_kbps;
                last_change = now;
            }
        } else if (loss_pct > 0.5) {
            // Мёртвая зона: ничего не меняем, но фиксируем наличие потерь
            last_loss_seen = now;
        } else {
            // Потерь почти нет: если давно тишина — повышаем
            if (std::chrono::duration_cast<std::chrono::seconds>(now - last_loss_seen).count() >= 5 &&
                std::chrono::duration_cast<std::chrono::milliseconds>(now - last_change).count() >= 2000) {
                int new_kbps = current_kbps * 11 / 10;
                if (new_kbps > preset.bitrate_kbps_max) new_kbps = preset.bitrate_kbps_max;
                if (new_kbps != current_kbps) {
                    LOG_INFO("Bitrate up: " + std::to_string(current_kbps) + " -> " +
                             std::to_string(new_kbps) + " kbps");
                    encoder.set_bitrate_kbps(new_kbps);
                    current_kbps = new_kbps;
                    last_change = now;
                }
            }
        }
    }

    LOG_INFO("Stopping components...");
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
