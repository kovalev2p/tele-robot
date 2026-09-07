#pragma once
#include <thread>
#include <atomic>
#include <SDL2/SDL.h>
#include "common/thread_safe_queue.hpp"
#include <string>

extern "C" {
#include <libavutil/frame.h>
}

class Renderer {
public:
    Renderer(ThreadSafeQueue<AVFrame*>& input_queue);
    ~Renderer();

    bool start(int width, int height, const std::string& title);
    void stop();
    void join();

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
};
