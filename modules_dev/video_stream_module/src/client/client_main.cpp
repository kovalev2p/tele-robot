#include "common/logger.hpp"
#include "client/receiver.hpp"
#include "client/decoder.hpp"
#include "client/renderer.hpp"
#include "client/stats_sender.hpp"
#include "config/config_loader.hpp"
#include <signal.h>
#include <atomic>
#include <iostream>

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
    Logger::instance().setFile("client.log");

    ClientConfig cfg;
    try {
        cfg = load_client_config("client.conf");
    } catch (const std::exception& e) {
        LOG_ERROR("Failed to load config: " + std::string(e.what()));
        return 1;
    }

    // Очереди
    ThreadSafeQueue<AVPacket*> received_queue(20);
    ThreadSafeQueue<AVFrame*> decoded_queue(10);

    // Освобождать элементы при выбросе из-за переполнения, иначе утечка
    // AVPacket/AVFrame на каждый выброшенный указатель.
    received_queue.set_deleter([](AVPacket* p) { av_packet_free(&p); });
    decoded_queue.set_deleter([](AVFrame* f) { av_frame_free(&f); });

    Receiver receiver(cfg.client_video_port, received_queue);
    Decoder decoder(received_queue, decoded_queue);
    Renderer renderer(decoded_queue);
    StatsSender stats_sender(cfg.server_ip, cfg.server_stats_port, receiver);

    if (!receiver.start()) {
        LOG_ERROR("Failed to start receiver");
        return 1;
    }
    if (!decoder.start()) {
        LOG_ERROR("Failed to start decoder");
        return 1;
    }
    if (!renderer.start(cfg.window_width, cfg.window_height, "Video Client")) {
        LOG_ERROR("Failed to start renderer");
        return 1;
    }
    if (!stats_sender.start()) {
        LOG_ERROR("Failed to start stats sender");
        return 1;
    }

    LOG_INFO("Client started. Press Ctrl+C to stop.");

    while (g_running) {
        // Рендерим кадр в главном потоке
        renderer.renderFrame();

        // Обрабатываем события SDL
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) {
                g_running = false;
            }
        }

        // Небольшая пауза для снижения нагрузки на CPU. 5 мс даёт 200 Гц опроса очереди —
        // с запасом покрывает любую разумную частоту кадров с сервера 
        // (при меньшей частоте сервера клиент будет отрисовывать прошлый кадр повторно)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    LOG_INFO("Stopping components...");
    receiver.stop();
    decoder.stop();
    renderer.stop();
    stats_sender.stop();
    receiver.join();
    decoder.join();
    renderer.join();
    stats_sender.join();

    LOG_INFO("Client stopped.");
    return 0;
}