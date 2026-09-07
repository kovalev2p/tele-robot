#include "common/logger.hpp"
#include "client/receiver.hpp"
#include "client/decoder.hpp"
#include "client/renderer.hpp"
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

    Logger::instance().setLevel(LogLevel::DEBUG);
    Logger::instance().setFile("client.log");

    int port = 12345;
    int width = 640;
    int height = 480;

    // Очереди
    ThreadSafeQueue<AVPacket*> received_queue(20);
    ThreadSafeQueue<AVFrame*> decoded_queue(10);

    Receiver receiver(port, received_queue);
    Decoder decoder(received_queue, decoded_queue);
    Renderer renderer(decoded_queue);

    if (!receiver.start()) {
        LOG_ERROR("Failed to start receiver");
        return 1;
    }
    if (!decoder.start()) {
        LOG_ERROR("Failed to start decoder");
        return 1;
    }
    if (!renderer.start(width, height, "Video Client")) {
        LOG_ERROR("Failed to start renderer");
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

        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }

    LOG_INFO("Stopping components...");
    receiver.stop();
    decoder.stop();
    renderer.stop();
    receiver.join();
    decoder.join();
    renderer.join();

    LOG_INFO("Client stopped.");
    return 0;
}