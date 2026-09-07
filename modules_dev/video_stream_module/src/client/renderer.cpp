#include "client/renderer.hpp"
#include "common/logger.hpp"
#include <stdexcept>

Renderer::Renderer(ThreadSafeQueue<AVFrame*>& input_queue)
    : in_queue_(input_queue), running_(false) {}

Renderer::~Renderer() {
    stop();
    join();
    if (texture_) SDL_DestroyTexture(texture_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    SDL_Quit();
}

bool Renderer::start(int width, int height, const std::string& title) {
    if (running_) return true;
    win_width_ = width;
    win_height_ = height;
    title_ = title;
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        LOG_ERROR("SDL_Init failed: " + std::string(SDL_GetError()));
        return false;
    }
    window_ = SDL_CreateWindow(title_.c_str(), SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                               win_width_, win_height_, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!window_) {
        LOG_ERROR("SDL_CreateWindow failed: " + std::string(SDL_GetError()));
        return false;
    }
    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED);
    if (!renderer_) {
        LOG_ERROR("SDL_CreateRenderer failed: " + std::string(SDL_GetError()));
        return false;
    }
    // Создаём текстуру с форматом YUV420P
    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_IYUV,
                                 SDL_TEXTUREACCESS_STREAMING, win_width_, win_height_);
    if (!texture_) {
        LOG_ERROR("SDL_CreateTexture failed: " + std::string(SDL_GetError()));
        return false;
    }
    running_ = true;
    thread_ = std::thread(&Renderer::run, this);
    LOG_INFO("Renderer started");
    return true;
}

void Renderer::stop() {
    running_ = false;
}

void Renderer::join() {
    if (thread_.joinable()) thread_.join();
}

void Renderer::run() {
    AVFrame* frame = nullptr;
    while (running_) {
        if (!in_queue_.pop(frame, 10)) {
            // Обрабатываем события SDL
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_QUIT) {
                    running_ = false;
                }
            }
            continue;
        }

        if (frame) {
            LOG_DEBUG("Renderer: got frame " + std::to_string(frame->pts) + ", size=" + std::to_string(frame->width) + "x" + std::to_string(frame->height) + ", format=" + std::to_string(frame->format));
        }

        // Проверяем, изменился ли размер кадра
        if (frame->width != win_width_ || frame->height != win_height_) {
            LOG_DEBUG("Frame size changed: " + std::to_string(frame->width) + "x" + std::to_string(frame->height));
            win_width_ = frame->width;
            win_height_ = frame->height;
            if (texture_) {
                SDL_DestroyTexture(texture_);
                texture_ = nullptr;
            }
            texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_IYUV,
                                         SDL_TEXTUREACCESS_STREAMING, win_width_, win_height_);
            if (!texture_) {
                LOG_ERROR("Failed to recreate texture: " + std::string(SDL_GetError()));
                av_frame_free(&frame);
                continue;
            }
            SDL_SetWindowSize(window_, win_width_, win_height_);
        }

        // Обновляем текстуру, если формат YUV420P
        if (frame->format == AV_PIX_FMT_YUV420P) {
            int ret = SDL_UpdateYUVTexture(texture_, nullptr,
                                           frame->data[0], frame->linesize[0],
                                           frame->data[1], frame->linesize[1],
                                           frame->data[2], frame->linesize[2]);
            if (ret < 0) {
                LOG_WARN("SDL_UpdateYUVTexture failed: " + std::string(SDL_GetError()));
            }
        } else {
            LOG_WARN("Unsupported pixel format: " + std::to_string(frame->format) + ", skipping frame");
            av_frame_free(&frame);
            continue;
        }


        // Отрисовка
        SDL_RenderClear(renderer_);
        SDL_RenderCopy(renderer_, texture_, nullptr, nullptr);
        SDL_RenderPresent(renderer_);
        av_frame_free(&frame);

        // Обрабатываем события SDL
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) {
                running_ = false;
            }
        }
        // Задержка для синхронизации ~30 fps
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }
    LOG_INFO("Renderer thread stopped");
}
