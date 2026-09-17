#include "common/logger.hpp"
#include "server/capture.hpp"
#include "server/encoder.hpp"
#include "server/sender.hpp"
#include "server/stats_receiver.hpp"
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
    Logger::instance().setFile("server.log");

    // Параметры сервера
    std::string device = "/dev/video0";
    int width = 640;
    int height = 480;
    int fps = 30;
    int bitrate_kbps = 1000; // 1 Mbps
    std::string dest_ip = "127.0.0.1";
    int dest_port = 12345;
    int stats_port = 12346;  // UDP-порт для приёма статистики от клиента

    // Очереди
    ThreadSafeQueue<AVFrame*> raw_queue(10);
    ThreadSafeQueue<AVPacket*> encoded_queue(20);

    // Создаём компоненты
    Capture capture(device, width, height, fps, raw_queue);
    Encoder encoder(width, height, bitrate_kbps, fps, raw_queue, encoded_queue);
    Sender sender(dest_ip, dest_port, encoded_queue);
    StatsReceiver stats_receiver(stats_port);

    if (!capture.start()) {
        LOG_ERROR("Failed to start capture");
        return 1;
    }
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

    while (g_running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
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
