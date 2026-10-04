#include "client/renderer.hpp"
#include "common/logger.hpp"

Renderer::Renderer(ThreadSafeQueue<AVFrame*>& input_queue)
    : in_queue_(input_queue), running_(false) {}

Renderer::~Renderer() {
    stop();
    join();
    if (texture_) SDL_DestroyTexture(texture_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    if (sws_ctx_) sws_freeContext(sws_ctx_);
    if (rgb_frame_) av_frame_free(&rgb_frame_);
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
    SDL_ShowWindow(window_);
    LOG_INFO("Window created");

    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer_) {
        LOG_ERROR("SDL_CreateRenderer failed: " + std::string(SDL_GetError()));
        return false;
    }
    SDL_RendererInfo info;
    SDL_GetRendererInfo(renderer_, &info);
    LOG_INFO("Renderer: " + std::string(info.name));

    // Создаём RGB текстуру
    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGB24,
                                 SDL_TEXTUREACCESS_STREAMING, win_width_, win_height_);
    if (!texture_) {
        LOG_ERROR("SDL_CreateTexture failed: " + std::string(SDL_GetError()));
        return false;
    }

    // Создаём контекст для конвертации YUV420P -> RGB24
    sws_ctx_ = sws_getContext(win_width_, win_height_, AV_PIX_FMT_YUV420P,
                              win_width_, win_height_, AV_PIX_FMT_RGB24,
                              SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!sws_ctx_) {
        LOG_ERROR("Failed to create sws context");
        return false;
    }
    rgb_frame_ = av_frame_alloc();
    rgb_frame_->format = AV_PIX_FMT_RGB24;
    rgb_frame_->width = win_width_;
    rgb_frame_->height = win_height_;
    if (av_frame_get_buffer(rgb_frame_, 32) < 0) {
        LOG_ERROR("Failed to allocate RGB frame");
        return false;
    }

    running_ = true;
    // Не создаём поток, рендеринг будет вызываться из главного цикла
    LOG_INFO("Renderer started");
    return true;
}

void Renderer::stop() {
    running_ = false;
}

void Renderer::join() {
    // Поток не создаётся, ничего не делаем
}

void Renderer::renderFrame() {
    if (!running_ || !renderer_) return;

    AVFrame* frame = nullptr;
    // Проверяем, есть ли кадр в очереди (неблокирующий pop с таймаутом 0)
    if (!in_queue_.pop(frame, 0)) {
        // Кадра пока нет. Если хотя бы один уже был — перерисовываем последнюю
        // текстуру, чтобы не мигать. Если нет — заливаем красным как индикатор
        // отсутствия данных.
        if (have_frame_) {
            SDL_RenderClear(renderer_);
            SDL_RenderCopy(renderer_, texture_, nullptr, nullptr);
            SDL_RenderPresent(renderer_);
        } else {
            SDL_SetRenderDrawColor(renderer_, 255, 0, 0, 255);
            SDL_RenderClear(renderer_);
            SDL_RenderPresent(renderer_);
        }
        return;
    }

    // Обрабатываем кадр
    if (frame->width != win_width_ || frame->height != win_height_) {
        // Изменился размер кадра.
        // Если это первый кадр — подгоняем окно под видео, чтобы сразу получить
        // правильные пропорции. Дальше размер окна не меняем: SDL_RenderCopy с nullptr
        // для dst-прямоугольника растянет текстуру на текущий размер окна.
        bool first_frame = !have_frame_;
        win_width_ = frame->width;
        win_height_ = frame->height;
        if (texture_) SDL_DestroyTexture(texture_);
        texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGB24,
                                     SDL_TEXTUREACCESS_STREAMING, win_width_, win_height_);
        if (!texture_) {
            LOG_ERROR("Failed to recreate texture: " + std::string(SDL_GetError()));
            av_frame_free(&frame);
            return;
        }
        if (first_frame) {
            SDL_SetWindowSize(window_, win_width_, win_height_);
        }
        if (sws_ctx_) sws_freeContext(sws_ctx_);
        sws_ctx_ = sws_getContext(win_width_, win_height_, AV_PIX_FMT_YUV420P,
                                  win_width_, win_height_, AV_PIX_FMT_RGB24,
                                  SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws_ctx_) {
            LOG_ERROR("Failed to recreate sws context");
            av_frame_free(&frame);
            return;
        }
        if (rgb_frame_) av_frame_free(&rgb_frame_);
        rgb_frame_ = av_frame_alloc();
        rgb_frame_->format = AV_PIX_FMT_RGB24;
        rgb_frame_->width = win_width_;
        rgb_frame_->height = win_height_;
        if (av_frame_get_buffer(rgb_frame_, 32) < 0) {
            LOG_ERROR("Failed to allocate RGB frame");
            av_frame_free(&frame);
            return;
        }
    }

    if (frame->format == AV_PIX_FMT_YUV420P) {
        sws_scale(sws_ctx_, frame->data, frame->linesize, 0, win_height_,
                  rgb_frame_->data, rgb_frame_->linesize);
    } else {
        LOG_WARN("Unsupported pixel format: " + std::to_string(frame->format));
        av_frame_free(&frame);
        return;
    }

    // Обновляем текстуру
    int ret = SDL_UpdateTexture(texture_, nullptr,
                                rgb_frame_->data[0], rgb_frame_->linesize[0]);
    if (ret < 0) {
        LOG_WARN("SDL_UpdateTexture failed: " + std::string(SDL_GetError()));
    }

    // Рендерим: nullptr для dst-прямоугольника означает «на весь рендерер»
    // (то есть на текущий размер окна), с автоматическим масштабированием.
    SDL_RenderClear(renderer_);
    SDL_RenderCopy(renderer_, texture_, nullptr, nullptr);
    SDL_RenderPresent(renderer_);

    // С этого момента есть что перерисовывать при пустой очереди
    have_frame_ = true;

    av_frame_free(&frame);
}

void Renderer::run() {
    // Оставляем пустым, т.к. рендеринг теперь в главном потоке
}
