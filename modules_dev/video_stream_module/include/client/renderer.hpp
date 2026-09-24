#pragma once
#include <thread>
#include <atomic>
#include <SDL2/SDL.h>
#include "common/thread_safe_queue.hpp"
#include <string>

extern "C" {
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
}

class Renderer {
public:
    Renderer(ThreadSafeQueue<AVFrame*>& input_queue);
    ~Renderer();

    bool start(int width, int height, const std::string& title);
    void stop();
    void join();

    // Новый метод для рендеринга из главного потока
    void renderFrame();

private:
    void run();

    ThreadSafeQueue<AVFrame*>& in_queue_;
    std::atomic<bool> running_;
    std::thread thread_;
    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* texture_ = nullptr;
    int win_width_ = 640, win_height_ = 480;
    std::string title_;

    // Для конвертации в RGB
    SwsContext* sws_ctx_ = nullptr;
    AVFrame* rgb_frame_ = nullptr;

    // Означает что хотя бы один кадр уже был отрисован.
    // Пока false — показываем текстуру / заливку (нет данных);
    // после первого кадра — при пустой очереди перерисовываем последнюю текстуру,
    // чтобы клиент не мигал в паузах между кадрами при любой частоте сервера.
    bool have_frame_ = false;
};
